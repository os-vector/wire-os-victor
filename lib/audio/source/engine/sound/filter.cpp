#include "engine/sound/filter.h"
#include "engine/sound/soundBank.h"
#include "KrotosVocoderFXDSP.h"
#include "util/logging/logging.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace Anki {
namespace AudioEngine {

namespace {

constexpr float kButterworthQ = 0.70710678f;
constexpr float kMaxCutoff = 0.45f * kSoundSampleRate;
constexpr uint32_t kMaximizerLookahead = 32;
constexpr float kKneeDepth = 0.172f;
constexpr float kKneeSlope = 0.1f;
constexpr float kKneeCurve = 0.0009f;

float CutoffFromAmount( float amount )
{
  if ( amount < 30.f ) {
    return 7000.f + ( 30.f - amount ) * 433.333f;
  }
  return 16.8f * std::exp2( ( 100.f - amount ) * 0.12433f );
}

float ReleaseCoefficient( float samples )
{
  return 1.f - std::exp( -1.f / std::max( samples, 1.f ) );
}

class Gain : public Filter {
public:
  explicit Gain( float decibels )
  : _gain( DecibelsToGain( decibels ) )
  {
  }

  void Process( float* samples, size_t count ) override
  {
    for ( size_t i = 0; i < count; ++i ) {
      samples[i] *= _gain;
    }
  }

private:
  float _gain;
};

class Compressor : public Filter {
public:
  explicit Compressor( const Json::Value& settings )
  : _threshold( DecibelsToGain( settings["threshold"].asFloat() ) )
  , _slope( 1.f / settings["ratio"].asFloat() - 1.f )
  , _attack( ReleaseCoefficient( settings["attack_ms"].asFloat() * kSoundSampleRate / 1000.f ) )
  , _release( ReleaseCoefficient( settings["release_ms"].asFloat() * kSoundSampleRate / 1000.f ) )
  , _gain( DecibelsToGain( settings["gain"].asFloat() ) )
  {
  }

  void Process( float* samples, size_t count ) override
  {
    for ( size_t i = 0; i < count; ++i ) {
      const float level = std::abs( samples[i] );
      _envelope += ( level - _envelope ) * ( ( level > _envelope ) ? _attack : _release );
      float gain = _gain;
      if ( _envelope > _threshold ) {
        gain *= std::pow( _envelope / _threshold, _slope );
      }
      samples[i] *= gain;
    }
  }

private:
  float _threshold;
  float _slope;
  float _attack;
  float _release;
  float _gain;
  float _envelope = 0.f;
};

class Limiter : public Filter {
public:
  Limiter( float threshold, float ratio, float knee, uint32_t lookahead, float release, float inputGain,
           float outputGain )
  : _threshold( DecibelsToGain( threshold - knee * kKneeDepth ) )
  , _knee( knee * kKneeDepth )
  , _slope( 1.f / ratio - 1.f )
  , _release( ReleaseCoefficient( release ) )
  , _inputGain( DecibelsToGain( inputGain ) )
  , _outputGain( DecibelsToGain( outputGain ) )
  , _delay( lookahead, 0.f )
  , _peaks( lookahead, 0.f )
  , _gains( lookahead, 1.f )
  , _gainSum( lookahead )
  {
  }

  uint32_t GetTail() const override
  {
    return static_cast<uint32_t>( _delay.size() );
  }

  void Process( float* samples, size_t count ) override
  {
    const size_t length = _delay.size();
    for ( size_t i = 0; i < count; ++i ) {
      const float in = samples[i] * _inputGain;
      const float target = GetTarget( std::abs( in ) );
      _envelope = ( target < _envelope ) ? target : _envelope + ( target - _envelope ) * _release;
      _gainSum += _envelope - _gains[_position];
      _gains[_position] = _envelope;
      samples[i] = _delay[_position] * static_cast<float>( _gainSum / length ) * _outputGain;
      _delay[_position] = in;
      _position = ( _position + 1 ) % length;
    }
  }

private:
  float GetTarget( float level )
  {
    const float expired = _peaks[_position];
    _peaks[_position] = level;
    if ( level >= _peak ) {
      SetPeak( level );
    } else if ( expired >= _peak ) {
      SetPeak( *std::max_element( _peaks.begin(), _peaks.end() ) );
    }
    return _target;
  }

  void SetPeak( float peak )
  {
    _peak = peak;
    if ( peak <= _threshold ) {
      _target = 1.f;
    } else if ( _knee > 0.f ) {
      const float over = 20.f * std::log10( peak / _threshold );
      _target = DecibelsToGain( std::min( over * ( kKneeSlope + kKneeCurve * over ), _knee ) - over );
    } else {
      _target = std::pow( peak / _threshold, _slope );
    }
  }

  float _threshold;
  float _knee;
  float _slope;
  float _release;
  float _inputGain;
  float _outputGain;
  std::vector<float> _delay;
  std::vector<float> _peaks;
  std::vector<float> _gains;
  double _gainSum;
  float _envelope = 1.f;
  float _peak = 0.f;
  float _target = 1.f;
  size_t _position = 0;
};

class Vocoder : public Filter {
public:
  explicit Vocoder( const Json::Value& settings )
  {
    _params.Reset();
    _params.iCarrier = settings["carrier"].asUInt();
    _params.fCarrierFrequency = settings["frequency"].asFloat();
    _params.fCarrierFrequencyMax = settings["frequency_max"].asFloat();
    _params.fCarrierFrequencyMin = settings["frequency_min"].asFloat();
    _params.iCarrierWaveform = settings["waveform"].asUInt();
    _params.fEnvelopeAttackTime = settings["attack_ms"].asFloat();
    _params.fEnvelopeReleaseTime = settings["release_ms"].asFloat();
    _params.iPitchTrackerAlgorithm = settings["pitch_tracker"].asUInt();
    for ( int i = 0; i < 8; ++i ) {
      _params.fEQSlider[i] = settings["eq"][i].asFloat();
    }
    _params.wetVol = settings["wet"].asFloat();
    _params.dryVol = settings["dry"].asFloat();
    _vocoder.Setup( &_params, false, kSoundSampleRate, &_allocator );
  }

  uint32_t GetTail() const override
  {
    return 2048;
  }

  void Process( float* samples, size_t count ) override
  {
    AkAudioBuffer buffer;
    buffer.AttachMono( samples, static_cast<AkUInt16>( count ) );
    _vocoder.Process( &buffer, &_params );
  }

private:
  class Allocator : public AK::IAkPluginMemAlloc {
  public:
    void* Malloc( size_t size ) override { return malloc( size ); }
    void Free( void* memory ) override { free( memory ); }
  };

  Allocator _allocator;
  KrotosVocoderFXParams _params;
  CKrotosVocoderFXDSP _vocoder;
};

} // namespace

void Biquad::SetCoefficients( double b0, double b1, double b2, double a0, double a1, double a2 )
{
  _b0 = b0 / a0;
  _b1 = b1 / a0;
  _b2 = b2 / a0;
  _a1 = a1 / a0;
  _a2 = a2 / a0;
  _enabled = true;
}

void Biquad::Set( const std::string& type, float frequency, float q, float gain )
{
  const double w = 2.0 * M_PI * std::min( frequency, kMaxCutoff ) / kSoundSampleRate;
  const double c = std::cos( w );
  const double alpha = std::sin( w ) / ( 2.0 * q );
  const double a = std::pow( 10.0, gain / 40.0 );
  const double shelf = 2.0 * std::sqrt( a ) * alpha;
  if ( type == "lowpass" ) {
    SetCoefficients( ( 1 - c ) / 2, 1 - c, ( 1 - c ) / 2, 1 + alpha, -2 * c, 1 - alpha );
  } else if ( type == "highpass" ) {
    SetCoefficients( ( 1 + c ) / 2, -( 1 + c ), ( 1 + c ) / 2, 1 + alpha, -2 * c, 1 - alpha );
  } else if ( type == "bandpass" ) {
    SetCoefficients( alpha, 0, -alpha, 1 + alpha, -2 * c, 1 - alpha );
  } else if ( type == "notch" ) {
    SetCoefficients( 1, -2 * c, 1, 1 + alpha, -2 * c, 1 - alpha );
  } else if ( type == "peak" ) {
    SetCoefficients( 1 + alpha * a, -2 * c, 1 - alpha * a, 1 + alpha / a, -2 * c, 1 - alpha / a );
  } else if ( type == "lowshelf" ) {
    SetCoefficients( a * ( ( a + 1 ) - ( a - 1 ) * c + shelf ), 2 * a * ( ( a - 1 ) - ( a + 1 ) * c ),
                     a * ( ( a + 1 ) - ( a - 1 ) * c - shelf ), ( a + 1 ) + ( a - 1 ) * c + shelf,
                     -2 * ( ( a - 1 ) + ( a + 1 ) * c ), ( a + 1 ) + ( a - 1 ) * c - shelf );
  } else {
    SetCoefficients( a * ( ( a + 1 ) + ( a - 1 ) * c + shelf ), -2 * a * ( ( a - 1 ) + ( a + 1 ) * c ),
                     a * ( ( a + 1 ) + ( a - 1 ) * c - shelf ), ( a + 1 ) - ( a - 1 ) * c + shelf,
                     2 * ( ( a - 1 ) - ( a + 1 ) * c ), ( a + 1 ) - ( a - 1 ) * c - shelf );
  }
}

void Biquad::SetLowpass( float amount )
{
  amount = std::max( 0.f, std::min( 100.f, amount ) );
  if ( amount != _amount ) {
    _amount = amount;
    Set( "lowpass", CutoffFromAmount( amount ), kButterworthQ, 0.f );
    _enabled = ( amount > 0.f );
  }
}

void Biquad::SetHighpass( float amount )
{
  amount = std::max( 0.f, std::min( 100.f, amount ) );
  if ( amount != _amount ) {
    _amount = amount;
    Set( "highpass", CutoffFromAmount( 100.f - amount ), kButterworthQ, 0.f );
    _enabled = ( amount > 0.f );
  }
}

void Biquad::Process( float* samples, size_t count )
{
  if ( !_enabled ) {
    return;
  }
  float z1 = _z1;
  float z2 = _z2;
  for ( size_t i = 0; i < count; ++i ) {
    const float in = samples[i];
    const float out = in * _b0 + z1;
    z1 = in * _b1 - out * _a1 + z2;
    z2 = in * _b2 - out * _a2;
    samples[i] = out;
  }
  _z1 = ( std::abs( z1 ) < 1e-15f ) ? 0.f : z1;
  _z2 = ( std::abs( z2 ) < 1e-15f ) ? 0.f : z2;
}

std::unique_ptr<Filter> Filter::Create( const FilterConfig& config )
{
  const Json::Value& settings = config.settings;
  const std::string& type = config.type;
  if ( type == "gain" ) {
    return std::make_unique<Gain>( settings["gain"].asFloat() );
  }
  if ( type == "compressor" ) {
    return std::make_unique<Compressor>( settings );
  }
  if ( type == "limiter" ) {
    const float samplesPerMs = kSoundSampleRate / 1000.f;
    const uint32_t lookahead = settings["lookahead_ms"].asFloat() * samplesPerMs;
    return std::make_unique<Limiter>( settings["threshold"].asFloat(), settings["ratio"].asFloat(), 0.f,
                                      std::max( lookahead, 1u ), settings["release_ms"].asFloat() * samplesPerMs,
                                      0.f, settings["gain"].asFloat() );
  }
  if ( type == "maximizer" ) {
    const float ceiling = settings["ceiling"].asFloat();
    return std::make_unique<Limiter>( ceiling, 1000.f, settings["knee"].asFloat(), kMaximizerLookahead,
                                      settings["release_ms"].asFloat() * kSoundSampleRate / 1000.f,
                                      ceiling - settings["threshold"].asFloat(), 0.f );
  }
  if ( type == "vocoder" ) {
    return std::make_unique<Vocoder>( settings );
  }
  auto biquad = std::make_unique<Biquad>();
  biquad->Set( type, settings["frequency"].asFloat(), settings["q"].asFloat(), settings["gain"].asFloat() );
  return biquad;
}

void FilterChain::Create( const std::vector<const FilterConfig*>& configs )
{
  for ( const FilterConfig* config : configs ) {
    _filters.push_back( Filter::Create( *config ) );
  }
}

void FilterChain::Process( float* samples, size_t count )
{
  for ( auto& filter : _filters ) {
    filter->Process( samples, count );
  }
}

uint32_t FilterChain::GetTail() const
{
  uint32_t tail = 0;
  for ( const auto& filter : _filters ) {
    tail += filter->GetTail();
  }
  return tail;
}

} // AudioEngine
} // Anki
