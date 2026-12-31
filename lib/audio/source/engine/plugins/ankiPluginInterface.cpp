/*
 * File: AnkiPluginInterface.cpp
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

#include "audioEngine/plugins/ankiPluginInterface.h"
#include "audioEngine/audioEngineController.h"


#ifndef EXCLUDE_ANKI_AUDIO_LIBS

#define USE_AUDIO_ENGINE 1
#include "audioEngine/plugins/akAlsaSinkPlugIn.h"
#include "audioEngine/plugins/streamingWavePortalPlugIn.h"
#else

namespace Anki {
namespace AudioEngine {
namespace PlugIns {
  class AkAlsaSinkPlugIn{};
  class StreamingWavePortalPlugIn{};
}
}
}
// If we're excluding the audio libs, don't link any of the audio engine
#define USE_AUDIO_ENGINE 0
#endif


namespace Anki {
namespace AudioEngine {
namespace PlugIns {

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
AnkiPluginInterface::AnkiPluginInterface()
{
}
  
AnkiPluginInterface::~AnkiPluginInterface()
{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// Streaming Wave Portal Plugin
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool AnkiPluginInterface::SetupStreamingWavePortalPlugIn()
{
  bool success = false;
#if USE_AUDIO_ENGINE
  using namespace PlugIns;
  // Register Wave file
  _streamingWavePortalPlugIn.reset( new StreamingWavePortalPlugIn() );
  success = _streamingWavePortalPlugIn->RegisterPlugIn();
#endif
  return success;
}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// Ak Alsa Sink Plugin
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool AnkiPluginInterface::SetupAkAlsaSinkPlugIn( AudioUInt32 affinityMask )
{
  bool success = false;
#if USE_AUDIO_ENGINE
  using namespace PlugIns;
  _akAlsaSinkPlugIn = std::make_unique<AkAlsaSinkPlugIn>();
  _akAlsaSinkPlugIn->SetAudioThreadAffinityMask( affinityMask );
  success = _akAlsaSinkPlugIn->RegisterPlugIn();
#endif // USE_AUDIO_ENGINE
  return success;
}
  
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool AnkiPluginInterface::AkAlsaSinkIsUsingSpeaker() const
{
  bool usingSpeaker = false;
#if USE_AUDIO_ENGINE
  usingSpeaker = (_akAlsaSinkPlugIn != nullptr) && _akAlsaSinkPlugIn->IsUsingSpeaker();
#endif
  return usingSpeaker;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
uint32_t AnkiPluginInterface::AkAlsaSinkGetSpeakerLatency_ms() const
{
  uint32_t latency = 0;
#if USE_AUDIO_ENGINE
  if (_akAlsaSinkPlugIn != nullptr) {
    latency = _akAlsaSinkPlugIn->GetSpeakerLatency_ms();
  }
#endif
  return latency;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
uint64_t AnkiPluginInterface::AkAlsaSinkGetLastAudibleSpeakerTime_ms() const
{
  uint64_t time_ms = 0;
#if USE_AUDIO_ENGINE
  if (_akAlsaSinkPlugIn != nullptr) {
    time_ms = _akAlsaSinkPlugIn->GetLastAudibleSpeakerTime_ms();
  }
#endif
  return time_ms;
}

  
} // PlugIns
} // AudioEngine
} // Anki

