#ifndef __AnkiAudio_SoundEngineComponent_H__
#define __AnkiAudio_SoundEngineComponent_H__

#include "audioEngine/audioCallback.h"
#include "audioEngine/audioEngineConfigDefines.h"
#include "audioEngine/audioScene.h"
#include "audioEngine/audioTypes.h"
#include "engine/sound/soundBank.h"
#include "engine/sound/soundMixer.h"
#include "engine/sound/speaker.h"
#include "util/helpers/noncopyable.h"
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Anki {
namespace AudioEngine {

class SoundEngineComponent : private Util::noncopyable {
public:
  using QuietEventFunc = std::function<bool( AudioEventId eventId )>;

  ~SoundEngineComponent();

  static SoundEngineComponent* GetInstance() { return sInstance; }

  bool Initialize( const SetupConfig& config );

  SoundMixer& GetMixer() { return *_mixer; }
  Speaker& GetSpeaker() { return _speaker; }
  const Speaker& GetSpeaker() const { return _speaker; }

  void Update( float deltaTime );
  void FlushCallbackQueue();

  AudioPlayingId PostEvent( AudioEventId eventId, AudioGameObject gameObject,
                            AudioCallbackContext* callbackContext = nullptr );
  void StopAllAudioEvents( AudioGameObject gameObject = kInvalidAudioGameObject );

  static void SetQuietEventFunc( QuietEventFunc&& func );
  static uint64_t GetLastNoisyEventTime_ms();
  static uint32_t GetAudioIdFromString( const std::string& name );

  bool SetRTPCValue( AudioParameterId parameterId, AudioRTPCValue rtpcValue, AudioGameObject gameObject,
                     AudioTimeMs valueChangeDuration = 0, AudioCurveType curve = AudioCurveType::Linear );
  bool SetRTPCValueWithPlayingId( AudioParameterId parameterId, AudioRTPCValue rtpcValue, AudioPlayingId playingId,
                                  AudioTimeMs valueChangeDuration = 0, AudioCurveType curve = AudioCurveType::Linear );
  bool SetSwitch( AudioSwitchGroupId switchGroupId, AudioSwitchStateId switchStateId, AudioGameObject gameObject );
  bool SetState( AudioStateGroupId stateGroupId, AudioStateId stateId );
  void SetRandomSeed( uint16_t seed );

  bool WriteAudioOutputCapture( bool write, const std::string& fileName );
  AudioGameObject GetDefaultGameObjectId() { return kInvalidAudioGameObject; }

  bool SetLogOutput( ErrorLevel, LogCallbackFunc ) { return true; }
  bool WriteProfilerCapture( bool, const std::string& ) { return false; }
  bool PrepareEvents( const std::vector<std::string>&, bool = true ) { return true; }
  bool PrepareGameSyncs( AudioGroupType, const AudioSceneStateGroup&, bool = true ) { return true; }
  bool RegisterAudioGameObject( AudioGameObject, const std::string& = "" ) { return true; }
  bool UnregisterAudioGameObject( AudioGameObject ) { return true; }
  void SetDefaultListeners( const std::vector<AudioGameObject>& ) {}
  bool GetRTPCValue( AudioParameterId, AudioGameObject, AudioPlayingId, AudioRTPCValue&, AudioRTPCValueType& )
  {
    return false;
  }
  bool SetGameObjectAuxSendValues( AudioGameObject, const std::vector<AudioAuxBusValue>& ) { return false; }
  bool SetGameObjectOutputBusVolume( AudioGameObject, AudioGameObject, AudioReal32 ) { return false; }
  AudioEngineCallbackId RegisterGlobalCallback( AudioEngineCallbackFlag, AudioEngineCallbackFunc&& )
  {
    return kInvalidAudioEngineCallbackId;
  }
  bool UnregisterGlobalCallback( AudioEngineCallbackId ) { return false; }

private:
  static SoundEngineComponent* sInstance;

  bool _isInitialized = false;
  std::string _assetPath;
  std::string _writePath;
  std::atomic<AudioPlayingId> _lastPlayingId{ kInvalidAudioPlayingId };

  SoundBank _bank;
  std::unique_ptr<SoundMixer> _mixer;
  Speaker _speaker;
};

} // AudioEngine
} // Anki

#endif // __AnkiAudio_SoundEngineComponent_H__
