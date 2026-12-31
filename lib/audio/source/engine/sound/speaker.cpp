#include "engine/sound/speaker.h"
#include "engine/sound/soundBank.h"
#include "engine/sound/soundMixer.h"
#include "util/logging/logging.h"
#include "util/threading/threadPriority.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <sched.h>
#ifdef STANDALONE_SIM
#include "vic_spkr_protocol.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include <alsa/asoundlib.h>
#endif

#define LOG_CHANNEL "Audio"

namespace Anki {
namespace AudioEngine {

namespace {

constexpr uint32_t kBlockSize = SoundMixer::kBlockSize;
constexpr uint32_t kBlockCount = 3;
constexpr float kAudiblePeak = 0.001f;
constexpr uint32_t kWaveHeaderSize = 44;

void WriteWaveHeader( std::ofstream& file, uint32_t dataSize )
{
  const auto write = [&file]( uint32_t value, size_t size ) {
    file.write( reinterpret_cast<const char*>( &value ), size );
  };
  file.seekp( 0 );
  file.write( "RIFF", 4 );
  write( kWaveHeaderSize - 8 + dataSize, 4 );
  file.write( "WAVEfmt ", 8 );
  write( 16, 4 );
  write( 1, 2 );
  write( 1, 2 );
  write( kSoundSampleRate, 4 );
  write( kSoundSampleRate * sizeof( int16_t ), 4 );
  write( sizeof( int16_t ), 2 );
  write( 16, 2 );
  file.write( "data", 4 );
  write( dataSize, 4 );
}

} // namespace

Speaker::~Speaker()
{
  Stop();
}

bool Speaker::Start( RenderFunc&& render, uint32_t affinityMask )
{
  if ( !Open() ) {
    Close();
    return false;
  }
  _render = std::move( render );
  _isRunning = true;
  _thread = std::thread( [this, affinityMask] {
#ifdef VICOS
    if ( affinityMask != 0 ) {
      cpu_set_t cpus;
      CPU_ZERO( &cpus );
      for ( uint32_t cpu = 0; cpu < 32; ++cpu ) {
        if ( affinityMask & ( 1u << cpu ) ) {
          CPU_SET( cpu, &cpus );
        }
      }
      sched_setaffinity( 0, sizeof( cpus ), &cpus );
    }
#endif
    Run();
  } );
  Util::SetThreadName( _thread.native_handle(), "Speaker" );

  sched_param priority{};
  priority.sched_priority = sched_get_priority_max( SCHED_FIFO );
  if ( pthread_setschedparam( _thread.native_handle(), SCHED_FIFO, &priority ) != 0 ) {
    LOG_INFO( "Speaker.Start.NoRealtime", "Running at normal priority" );
  }
  return true;
}

void Speaker::Stop()
{
  if ( _thread.joinable() ) {
    _isRunning = false;
    _thread.join();
  }
  Close();
  StopCapture();
}

void Speaker::SetPlaybackCallback( const PlaybackFunc& callback )
{
  std::lock_guard<std::mutex> lock{ _callbackMutex };
  _playbackCallback = callback;
}

bool Speaker::StartCapture( const std::string& path )
{
  std::lock_guard<std::mutex> lock{ _captureMutex };
  _capture = std::ofstream( path, std::ios::binary );
  WriteWaveHeader( _capture, 0 );
  return _capture.good();
}

bool Speaker::StopCapture()
{
  std::lock_guard<std::mutex> lock{ _captureMutex };
  if ( !_capture.is_open() ) {
    return false;
  }
  WriteWaveHeader( _capture, static_cast<uint32_t>( _capture.tellp() ) - kWaveHeaderSize );
  _capture.close();
  return true;
}

void Speaker::RenderBlock( int16_t* samples )
{
  float mix[kBlockSize];
  const bool hasData = _render( mix );
  _isUsingSpeaker = hasData;

  float peak = 0.f;
  for ( uint32_t i = 0; i < kBlockSize; ++i ) {
    peak = std::max( peak, std::abs( mix[i] ) );
    samples[i] = static_cast<int16_t>( std::max( -1.f, std::min( 1.f, mix[i] ) ) * 32767.f );
  }
  if ( peak >= kAudiblePeak ) {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    _lastAudibleTime_ms = std::chrono::duration_cast<std::chrono::milliseconds>( now ).count();
  }

  {
    std::lock_guard<std::mutex> lock{ _callbackMutex };
    memcpy( _chunk + _chunkSize, samples, kBlockSize * sizeof( int16_t ) );
    _chunkSize += kBlockSize;
    _chunkHasData |= hasData;
    if ( _chunkSize == PlugIns::AkAlsaSinkPluginTypes::kAkAlsaSinkBufferSize ) {
      if ( _playbackCallback != nullptr ) {
        _playbackCallback( _chunk, _chunkHasData );
      }
      _chunkSize = 0;
      _chunkHasData = false;
    }
  }

  std::lock_guard<std::mutex> lock{ _captureMutex };
  if ( _capture.is_open() ) {
    _capture.write( reinterpret_cast<const char*>( samples ), kBlockSize * sizeof( int16_t ) );
  }
}

#ifdef STANDALONE_SIM

bool Speaker::Open()
{
  const char* destination = getenv( "VIC_SPKR_UDP" );
  std::string host = ( destination != nullptr && destination[0] != '\0' ) ? destination : "127.0.0.1";
  int port = 5805;
  const size_t colon = host.find( ':' );
  if ( colon != std::string::npos ) {
    port = atoi( host.c_str() + colon + 1 );
    host.resize( colon );
  }
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons( static_cast<uint16_t>( port ) );
  address.sin_addr.s_addr = inet_addr( host.c_str() );
  _socket = socket( AF_INET, SOCK_DGRAM, 0 );
  if ( _socket < 0 || connect( _socket, reinterpret_cast<sockaddr*>( &address ), sizeof( address ) ) != 0 ) {
    LOG_ERROR( "Speaker.Open", "Can't send audio to %s:%d: %s", host.c_str(), port, strerror( errno ) );
    return false;
  }
  _latency_ms = kBlockCount * kBlockSize * 1000 / kSoundSampleRate;
  return true;
}

void Speaker::Close()
{
  if ( _socket >= 0 ) {
    close( _socket );
    _socket = -1;
  }
}

void Speaker::Run()
{
  using Clock = std::chrono::steady_clock;
  constexpr std::chrono::microseconds kBlockTime{ kBlockSize * 1000000ull / kSoundSampleRate };
  VicSpkrChunk chunk{};
  chunk.magic = VIC_SPKR_MAGIC;
  chunk.version = VIC_SPKR_VERSION;
  chunk.sampleRate = kSoundSampleRate;
  chunk.nsamples = kBlockSize;
  const size_t size = sizeof( chunk ) - sizeof( chunk.samples ) + kBlockSize * sizeof( int16_t );
  Clock::time_point next = Clock::now();
  while ( _isRunning ) {
    RenderBlock( chunk.samples );
    send( _socket, &chunk, size, MSG_DONTWAIT );
    ++chunk.seq;
    next += kBlockTime;
    if ( Clock::now() > next + std::chrono::milliseconds( 250 ) ) {
      next = Clock::now();
    }
    std::this_thread::sleep_until( next );
  }
}

#else

bool Speaker::Open()
{
  int error = snd_pcm_open( &_pcm, "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK );
  if ( error < 0 ) {
    LOG_ERROR( "Speaker.Open", "Can't open the speaker: %s", snd_strerror( error ) );
    return false;
  }

  snd_pcm_hw_params_t* hardware;
  snd_pcm_hw_params_alloca( &hardware );
  snd_pcm_hw_params_any( _pcm, hardware );
  snd_pcm_uframes_t periodSize = kBlockSize;
  snd_pcm_uframes_t bufferSize = kBlockSize * kBlockCount;
  if ( ( error = snd_pcm_hw_params_set_access( _pcm, hardware, SND_PCM_ACCESS_RW_INTERLEAVED ) ) < 0 ||
       ( error = snd_pcm_hw_params_set_format( _pcm, hardware, SND_PCM_FORMAT_S16_LE ) ) < 0 ||
       ( error = snd_pcm_hw_params_set_rate( _pcm, hardware, kSoundSampleRate, 0 ) ) < 0 ||
       ( error = snd_pcm_hw_params_set_channels( _pcm, hardware, 1 ) ) < 0 ||
       ( error = snd_pcm_hw_params_set_period_size_near( _pcm, hardware, &periodSize, nullptr ) ) < 0 ||
       ( error = snd_pcm_hw_params_set_buffer_size_near( _pcm, hardware, &bufferSize ) ) < 0 ||
       ( error = snd_pcm_hw_params( _pcm, hardware ) ) < 0 ) {
    LOG_ERROR( "Speaker.Open", "Can't configure the speaker: %s", snd_strerror( error ) );
    return false;
  }

  snd_pcm_sw_params_t* software;
  snd_pcm_sw_params_alloca( &software );
  if ( ( error = snd_pcm_sw_params_current( _pcm, software ) ) < 0 ||
       ( error = snd_pcm_sw_params_set_start_threshold( _pcm, software, 2 * kBlockSize ) ) < 0 ||
       ( error = snd_pcm_sw_params_set_avail_min( _pcm, software, kBlockSize ) ) < 0 ||
       ( error = snd_pcm_sw_params( _pcm, software ) ) < 0 ||
       ( error = snd_pcm_prepare( _pcm ) ) < 0 ) {
    LOG_ERROR( "Speaker.Open", "Can't start the speaker: %s", snd_strerror( error ) );
    return false;
  }

  _latency_ms = static_cast<uint32_t>( bufferSize * 1000 / kSoundSampleRate );
  LOG_INFO( "Speaker.Open", "period %lu buffer %lu latency %u ms", periodSize, bufferSize, _latency_ms.load() );
  return true;
}

void Speaker::Close()
{
  if ( _pcm != nullptr ) {
    snd_pcm_drop( _pcm );
    snd_pcm_close( _pcm );
    _pcm = nullptr;
  }
}

void Speaker::Run()
{
  int16_t samples[kBlockSize];
  while ( _isRunning ) {
    int error = snd_pcm_wait( _pcm, 100 );
    if ( error >= 0 ) {
      const snd_pcm_sframes_t available = snd_pcm_avail_update( _pcm );
      if ( available >= static_cast<snd_pcm_sframes_t>( kBlockSize ) ) {
        RenderBlock( samples );
        error = static_cast<int>( snd_pcm_writei( _pcm, samples, kBlockSize ) );
      } else {
        error = static_cast<int>( std::min<snd_pcm_sframes_t>( available, 0 ) );
      }
    }
    if ( error < 0 ) {
      LOG_WARNING( "Speaker.Run.Recovering", "%s", snd_strerror( error ) );
      if ( snd_pcm_recover( _pcm, error, 1 ) < 0 ) {
        std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
      }
    }
  }
}

#endif

} // AudioEngine
} // Anki
