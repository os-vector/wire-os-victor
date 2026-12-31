/*
 * File: AnkiPluginInterface.h
 *
 * Author: Jordan Rivas
 * Created: 4/05/2016
 *
 * Description: This class wraps Audio Engine custom plugins to allow the app’s objects to interface with them. The
 *              interface is intended to remove the complexities of compile issues since the Audio Engine can be
 *              complied out of the project.
 *
 * Copyright: Anki, Inc. 2016
 *
 */

#ifndef __AnkiAudio_AnkiPluginInterface_H__
#define __AnkiAudio_AnkiPluginInterface_H__


#include "audioEngine/audioExport.h"
#include "audioEngine/audioEngineConfigDefines.h"
#include "audioEngine/audioTools/standardWaveDataContainer.h"
#include "util/helpers/noncopyable.h"
#include <cstdint>
#include <functional>
#include <memory>

namespace Anki {
namespace AudioEngine {

class AudioEngineController;

namespace PlugIns {
class AkAlsaSinkPlugIn;
class StreamingWavePortalPlugIn;


class AUDIOENGINE_EXPORT AnkiPluginInterface : private Anki::Util::noncopyable {
  
public:
  AnkiPluginInterface();
  
  ~AnkiPluginInterface();

  // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  // Streaming Wave Portal Plugin
  // Interface directly with StreamingWavePortalPlugIn
  // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  bool SetupStreamingWavePortalPlugIn();
  
  StreamingWavePortalPlugIn* const GetStreamingWavePortalPlugIn() const { return _streamingWavePortalPlugIn.get(); }
  
  // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  // AK ALSA Sink Plugin
  // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  bool SetupAkAlsaSinkPlugIn( AudioUInt32 affinityMask = SetupConfig::ThreadProperties::kInvalidAffinityMask );
  
  AkAlsaSinkPlugIn* const GetAlsaSinkPlugIn() const { return _akAlsaSinkPlugIn.get(); }
  
  // Returns true if we are currently playing sound through the speaker
  bool AkAlsaSinkIsUsingSpeaker() const;
  
  // Get the maximum speaker 'latency', which is the max delay between when we
  // command audio to be played and it actually gets played on the speaker
  uint32_t AkAlsaSinkGetSpeakerLatency_ms() const;

  uint64_t AkAlsaSinkGetLastAudibleSpeakerTime_ms() const;

private:
  
//  AudioEngineController& _parentAudioController;
  
  // Custom Plugins Instance
  std::unique_ptr<AkAlsaSinkPlugIn>           _akAlsaSinkPlugIn;
  std::unique_ptr<StreamingWavePortalPlugIn>  _streamingWavePortalPlugIn;
};

} // PlugIns
} // AudioEngine
} // Anki

#endif /* __Basestation_Audio_AnkiPluginInterface_H__ */
