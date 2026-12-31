#include "engine/sound/soundEngineComponent.h"
#include "util/fileUtils/fileUtils.h"
#include "util/logging/logging.h"
#include <chrono>
#include <mutex>
#include <random>
#include <unordered_map>

#define LOG_CHANNEL "Audio"

namespace Anki {
namespace AudioEngine {

SoundEngineComponent* SoundEngineComponent::sInstance = nullptr;

namespace {

std::mutex sCallbackQueueMutex;
std::vector<std::pair<AudioCallbackContext*, AudioCompletionCallbackInfo>> sCallbackQueue;

std::mutex sNoisyEventMutex;
SoundEngineComponent::QuietEventFunc sQuietEventFunc;
std::unordered_map<AudioEventId, bool> sIsNoisyEventCache;
int sNumNoisyEventsPlaying = 0;
uint64_t sLastNoisyEventTime_ms = 0;

uint64_t GetSteadyTime_ms()
{
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>( now ).count();
}

bool IsNoisyEvent( AudioEventId eventId )
{
  std::lock_guard<std::mutex> lock{ sNoisyEventMutex };
  const auto it = sIsNoisyEventCache.find( eventId );
  if ( it != sIsNoisyEventCache.end() ) {
    return it->second;
  }
  const bool isNoisy = !( sQuietEventFunc && sQuietEventFunc( eventId ) );
  sIsNoisyEventCache.emplace( eventId, isNoisy );
  return isNoisy;
}

void OnNoisyEvent( int change )
{
  std::lock_guard<std::mutex> lock{ sNoisyEventMutex };
  sNumNoisyEventsPlaying += change;
  sLastNoisyEventTime_ms = GetSteadyTime_ms();
}

void ExecuteOrQueueCallback( AudioCallbackContext* context, const AudioCompletionCallbackInfo& info )
{
  if ( context->GetExecuteAsync() ) {
    context->HandleCallback( info );
  } else {
    std::lock_guard<std::mutex> lock{ sCallbackQueueMutex };
    sCallbackQueue.emplace_back( context, info );
  }
}

uint32_t ToSamples( AudioTimeMs time_ms )
{
  return static_cast<uint32_t>( time_ms ) * ( kSoundSampleRate / 1000 );
}

CurveShape ToCurveShape( AudioCurveType curve )
{
  switch ( curve ) {
    case AudioCurveType::Linear:
      return CurveShape::Linear;
    case AudioCurveType::SCurve:
      return CurveShape::SCurve;
    case AudioCurveType::InversedSCurve:
      return CurveShape::InverseSCurve;
    case AudioCurveType::Sine:
      return CurveShape::Sine;
    case AudioCurveType::SineReciprocal:
      return CurveShape::SineReciprocal;
    case AudioCurveType::Exp1:
      return CurveShape::Exp1;
    case AudioCurveType::Exp3:
      return CurveShape::Exp3;
    case AudioCurveType::Log1:
      return CurveShape::Log1;
    case AudioCurveType::Log3:
      return CurveShape::Log3;
  }
  return CurveShape::Linear;
}

} // namespace

SoundEngineComponent::~SoundEngineComponent()
{
  sInstance = nullptr;
  _speaker.Stop();
}

bool SoundEngineComponent::Initialize( const SetupConfig& config )
{
  _assetPath = config.assetFilePath;
  _writePath = config.writeFilePath;
  if ( !_bank.Load( _assetPath ) ) {
    LOG_ERROR( "SoundEngineComponent.Initialize", "Can't load the sounds in %s", _assetPath.c_str() );
    return false;
  }
  _mixer = std::make_unique<SoundMixer>( _bank );
  _mixer->SetRandomSeed( std::random_device{}() );
  _isInitialized = _speaker.Start( [this]( float* samples ) {
    return _mixer->Render( samples );
  }, config.threadLowEngine.affinityMask );
  sInstance = this;
  return _isInitialized;
}

void SoundEngineComponent::Update( float deltaTime )
{
  if ( _isInitialized ) {
    _mixer->Commit();
  }
}

void SoundEngineComponent::FlushCallbackQueue()
{
  std::unique_lock<std::mutex> lock{ sCallbackQueueMutex };
  const auto callbacks = std::move( sCallbackQueue );
  sCallbackQueue.clear();
  lock.unlock();
  for ( const auto& entry : callbacks ) {
    entry.first->HandleCallback( entry.second );
  }
}

AudioPlayingId SoundEngineComponent::PostEvent( AudioEventId eventId, AudioGameObject gameObject,
                                                AudioCallbackContext* callbackContext )
{
  if ( !_isInitialized || !_mixer->HasEvent( eventId ) ) {
    return kInvalidAudioPlayingId;
  }
  const bool isNoisy = IsNoisyEvent( eventId );
  if ( isNoisy ) {
    OnNoisyEvent( 1 );
  }
  const AudioPlayingId playingId = ++_lastPlayingId;
  _mixer->PostEvent( eventId, gameObject, playingId, [=]( AudioPlayingId ) {
    if ( isNoisy ) {
      OnNoisyEvent( -1 );
    }
    if ( callbackContext != nullptr ) {
      ExecuteOrQueueCallback( callbackContext, AudioCompletionCallbackInfo( gameObject, playingId, eventId ) );
    }
  } );
  return playingId;
}

void SoundEngineComponent::StopAllAudioEvents( AudioGameObject gameObject )
{
  if ( _isInitialized ) {
    _mixer->StopAll( gameObject );
  }
}

void SoundEngineComponent::SetQuietEventFunc( QuietEventFunc&& func )
{
  std::lock_guard<std::mutex> lock{ sNoisyEventMutex };
  sQuietEventFunc = std::move( func );
}

uint64_t SoundEngineComponent::GetLastNoisyEventTime_ms()
{
  std::lock_guard<std::mutex> lock{ sNoisyEventMutex };
  return ( sNumNoisyEventsPlaying > 0 ) ? GetSteadyTime_ms() : sLastNoisyEventTime_ms;
}

uint32_t SoundEngineComponent::GetAudioIdFromString( const std::string& name )
{
  return SoundId( name );
}

bool SoundEngineComponent::SetRTPCValue( AudioParameterId parameterId, AudioRTPCValue rtpcValue,
                                         AudioGameObject gameObject, AudioTimeMs valueChangeDuration,
                                         AudioCurveType curve )
{
  if ( _isInitialized ) {
    _mixer->SetParameter( parameterId, rtpcValue, gameObject, kInvalidAudioPlayingId, ToSamples( valueChangeDuration ),
                          ToCurveShape( curve ) );
  }
  return _isInitialized;
}

bool SoundEngineComponent::SetRTPCValueWithPlayingId( AudioParameterId parameterId, AudioRTPCValue rtpcValue,
                                                      AudioPlayingId playingId, AudioTimeMs valueChangeDuration,
                                                      AudioCurveType curve )
{
  if ( _isInitialized ) {
    _mixer->SetParameter( parameterId, rtpcValue, kInvalidAudioGameObject, playingId, ToSamples( valueChangeDuration ),
                          ToCurveShape( curve ) );
  }
  return _isInitialized;
}

bool SoundEngineComponent::SetSwitch( AudioSwitchGroupId switchGroupId, AudioSwitchStateId switchStateId,
                                      AudioGameObject gameObject )
{
  if ( _isInitialized ) {
    _mixer->SetSwitch( switchGroupId, switchStateId, gameObject );
  }
  return _isInitialized;
}

bool SoundEngineComponent::SetState( AudioStateGroupId stateGroupId, AudioStateId stateId )
{
  if ( _isInitialized ) {
    _mixer->SetState( stateGroupId, stateId );
  }
  return _isInitialized;
}

void SoundEngineComponent::SetRandomSeed( uint16_t seed )
{
  if ( _isInitialized ) {
    _mixer->SetRandomSeed( seed );
  }
}

bool SoundEngineComponent::WriteAudioOutputCapture( bool write, const std::string& fileName )
{
  if ( !write ) {
    return _speaker.StopCapture();
  }
  return _speaker.StartCapture( Util::FileUtils::FullFilePath( { _writePath, fileName } ) );
}

} // AudioEngine
} // Anki
