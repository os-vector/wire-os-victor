#ifndef __AnkiAudio_SoundMixer_H__
#define __AnkiAudio_SoundMixer_H__

#include "audioEngine/audioTools/streamingWaveDataInstance.h"
#include "audioEngine/audioTypes.h"
#include "engine/sound/filter.h"
#include "engine/sound/soundBank.h"
#include "util/helpers/noncopyable.h"
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <unordered_map>
#include <vector>

namespace Anki {
namespace AudioEngine {

class SoundMixer : private Util::noncopyable {
public:
  static constexpr uint32_t kBlockSize = 512;

  using StreamPtr = std::shared_ptr<StreamingWaveDataInstance>;
  using OpenStreamFunc = std::function<StreamPtr( uint8_t streamId )>;
  using CloseStreamFunc = std::function<void( uint8_t streamId )>;
  using DoneFunc = std::function<void( AudioPlayingId playingId )>;

  explicit SoundMixer( const SoundBank& bank );
  ~SoundMixer();

  void SetStreamFuncs( const OpenStreamFunc& open, const CloseStreamFunc& close );
  void SetRandomSeed( uint32_t seed );

  bool HasEvent( AudioEventId eventId ) const { return _bank.FindEvent( eventId ) != nullptr; }

  void PostEvent( AudioEventId eventId, AudioGameObject gameObject, AudioPlayingId playingId, DoneFunc&& done );
  void StopAll( AudioGameObject gameObject );
  void SetParameter( AudioParameterId parameterId, float value, AudioGameObject gameObject, AudioPlayingId playingId,
                     uint32_t fade, CurveShape shape );
  void SetSwitch( uint32_t group, uint32_t value, AudioGameObject gameObject );
  void SetState( uint32_t group, uint32_t value );
  void Commit();

  bool Render( float* out );

private:
  struct Fade {
    float from = 1.f;
    float to = 1.f;
    uint32_t position = 0;
    uint32_t length = 0;
    CurveShape shape = CurveShape::Linear;

    float GetValue() const;
    bool IsDone() const { return position >= length; }
    void Start( float target, uint32_t fadeLength, CurveShape fadeShape );
    void Advance( uint32_t samples ) { position = IsDone() ? length : position + samples; }
  };

  struct Playback {
    AudioPlayingId id;
    AudioGameObject gameObject;
    DoneFunc done;
  };
  using PlaybackPtr = std::shared_ptr<Playback>;

  struct Voice {
    uint32_t position = 0;
    float fraction = 0.f;
    uint32_t loopsLeft = 1;
    bool sourceDone = false;
    uint32_t tail = 0;

    StreamPtr stream;
    std::vector<float> streamData;
    bool streamDone = false;

    uint32_t cachedBlocks[2] = { UINT32_MAX, UINT32_MAX };
    float cache[2][SoundData::kBlockSamples];

    float volume = 0.f;
    float pitch = 0.f;
    float gain = 0.f;
    bool hasGain = false;
    Biquad lowpass;
    Biquad highpass;
    FilterChain filters;
  };

  struct Instance {
    int node = kNone;
    Instance* parent = nullptr;
    PlaybackPtr playback;
    uint32_t delay = 0;
    Fade fade;
    Fade pauseFade;
    bool stopping = false;
    bool paused = false;
    bool finished = false;
    uint64_t age = 0;

    std::vector<std::unique_ptr<Instance>> children;
    uint32_t nextItem = 0;
    uint32_t loopsDone = 0;
    uint32_t untilNext = 0;
    bool sequenceDone = false;
    uint32_t switchValue = 0;

    std::unique_ptr<Voice> voice;
  };
  using InstancePtr = std::unique_ptr<Instance>;

  struct ParameterValue {
    AudioGameObject gameObject;
    AudioPlayingId playingId;
    Fade fade;
    float current;
    bool resetting;
  };

  struct PendingAction {
    const SoundAction* action;
    PlaybackPtr playback;
    uint32_t delay;
  };

  struct PlaylistState {
    std::deque<int> recent;
    std::vector<bool> played;
    uint32_t next = 0;
  };

  struct StateValue {
    uint32_t previous = 0;
    uint32_t current = 0;
    Fade fade;
  };

  struct BusState {
    float samples[kBlockSize];
    bool hasInput = false;
    uint32_t tail = 0;
    float gain = 0.f;
    bool hasGain = false;
    FilterChain filters;
    uint32_t sinceInput = UINT32_MAX;
    std::vector<Fade> ducks;
    float duckGain = 1.f;
  };

  struct PitchFade {
    int node;
    AudioGameObject gameObject;
    Fade fade;
  };

  using Command = std::function<void()>;

  void Enqueue( Command&& command );
  void RunCommands();
  void RunPendingActions();
  void RunAction( const SoundAction& action, const PlaybackPtr& playback );
  void Finish();

  InstancePtr StartInstance( int node, Instance* parent, const PlaybackPtr& playback );
  bool StartVoice( Instance& instance );
  bool MakeRoom( const Instance& instance );
  uint32_t ProcessInstance( Instance& instance, uint32_t offset, float gainFrom, float gainTo );
  uint32_t ProcessChildren( Instance& instance, uint32_t offset, float gainFrom, float gainTo );
  uint32_t ProcessPlaylist( Instance& instance, uint32_t offset, float gainFrom, float gainTo );
  uint32_t ProcessVoice( Instance& instance, uint32_t offset, float gainFrom, float gainTo );
  uint32_t ProcessAll( Instance& instance, uint32_t offset, float gainFrom, float gainTo );
  void UpdateLiveSwitch( Instance& instance );
  void StartCase( Instance& instance );
  bool StartNextItem( Instance& instance, uint32_t delay );
  int PickItem( int node );
  void CloseVoices( Instance& instance );

  uint32_t ReadSound( const SoundNode& node, Voice& voice, float ratio, float* out, uint32_t count );
  uint32_t ReadStream( Voice& voice, float ratio, float* out, uint32_t count );
  float GetSample( const SoundData& sound, Voice& voice, uint32_t position ) const;
  uint32_t GetRemaining( const Instance& instance ) const;

  bool IsInside( int node, int ancestor ) const;
  template <class Func>
  void ForEachMatch( const SoundAction& action, AudioGameObject gameObject, Func&& func );
  template <class Func>
  void MatchInstance( Instance& instance, const SoundAction& action, AudioGameObject gameObject, Func&& func );
  template <class Func>
  static void ForEachVoice( std::vector<InstancePtr>& instances, Func&& func );
  float GetPriority( int node ) const;
  void StopInstance( Instance& instance, uint32_t fade, CurveShape shape );

  void ApplyParameter( AudioParameterId parameterId, float value, AudioGameObject gameObject, AudioPlayingId playingId,
                       uint32_t fade, CurveShape shape );
  void ResetParameter( AudioParameterId parameterId, AudioGameObject gameObject, bool everywhere );
  void ApplyState( int group, uint32_t value );
  int FindStateGroup( uint32_t group ) const;
  void AdvanceParameters();
  float ReadParameter( AudioParameterId parameterId, AudioGameObject gameObject, AudioPlayingId playingId ) const;
  uint32_t ReadSwitch( const SoundNode& node, const Playback& playback ) const;
  float GetStateVolume( const std::vector<StateVolumes>& states ) const;

  struct Properties {
    float volume = 0.f;
    float pitch = 0.f;
    float lowpass = 0.f;
    float highpass = 0.f;
  };
  void AddCurves( const std::vector<Curve>& curves, AudioGameObject gameObject, AudioPlayingId playingId,
                  Properties& properties ) const;

  void MixInto( int bus, const float* samples, uint32_t offset, uint32_t count, float gainFrom, float gainTo );
  void UpdateDucks();
  float GetBusVolume( int bus ) const;
  bool MixBuses( float* out );

  const SoundBank& _bank;
  OpenStreamFunc _openStream;
  CloseStreamFunc _closeStream;
  std::minstd_rand _random;

  std::mutex _commandMutex;
  std::vector<Command> _pending;
  std::vector<Command> _committed;
  std::vector<Command> _running;

  std::unordered_map<AudioParameterId, std::vector<ParameterValue>> _parameters;

  std::vector<InstancePtr> _instances;
  std::vector<PlaybackPtr> _playbacks;
  std::vector<PendingAction> _actions;
  std::vector<PitchFade> _pitchFades;
  std::unordered_map<int, PlaylistState> _playlists;
  std::map<std::pair<uint32_t, AudioGameObject>, uint32_t> _switches;
  std::vector<StateValue> _states;
  std::vector<BusState> _buses;
  std::vector<int> _busOrder;
  std::vector<int> _nodeBuses;
  uint64_t _age = 0;
};

} // AudioEngine
} // Anki

#endif // __AnkiAudio_SoundMixer_H__
