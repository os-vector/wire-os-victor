/*
 * File: akAlsaSinkPlugIn.cpp
 *
 * Author: Matt Michini
 * Created: 6/19/2018
 *
 * Description: This wraps the AkAlsaSink plug-in instance. This is intended to be interacted with at app level.
 *
 *
 * Copyright: Anki, Inc. 2018
 */


#include "audioEngine/plugins/akAlsaSinkPlugIn.h"

#include "engine/sound/soundEngineComponent.h"
#include "audioEngine/audioEngineConfigDefines.h"

#include "util/logging/logging.h"

namespace Anki {
namespace AudioEngine {
namespace PlugIns {


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
AkAlsaSinkPlugIn::AkAlsaSinkPlugIn()
: _audioThreadAffinityMask(SetupConfig::ThreadProperties::kInvalidAffinityMask)
{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
AkAlsaSinkPlugIn::~AkAlsaSinkPlugIn()
{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool AkAlsaSinkPlugIn::RegisterPlugIn()
{
  return true;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool AkAlsaSinkPlugIn::IsUsingSpeaker() const
{
  bool usingSpeaker = false;
  const auto* engine = SoundEngineComponent::GetInstance();
  if (engine != nullptr) {
    usingSpeaker = engine->GetSpeaker().IsUsingSpeaker();
  }
  return usingSpeaker;
}
  
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
uint32_t AkAlsaSinkPlugIn::GetSpeakerLatency_ms() const
{
  uint32_t latency = 0;
  const auto* engine = SoundEngineComponent::GetInstance();
  if (engine != nullptr) {
    latency = engine->GetSpeaker().GetLatency_ms();
  }
  return latency;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
uint64_t AkAlsaSinkPlugIn::GetLastAudibleSpeakerTime_ms() const
{
  uint64_t time_ms = 0;
  const auto* engine = SoundEngineComponent::GetInstance();
  if (engine != nullptr) {
    time_ms = engine->GetSpeaker().GetLastAudibleTime_ms();
  }
  return time_ms;
}
  

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
uint32_t AkAlsaSinkPlugIn::GetSampleRate() const
{
  return AkAlsaSinkPluginTypes::kAkAlsaSinkSampleRate;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
uint8_t  AkAlsaSinkPlugIn::GetNumberOfChannels() const
{
  return AkAlsaSinkPluginTypes::kAkAlsaSinkChannelCount;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  void AkAlsaSinkPlugIn::SetPlaybackBufferCallback(const AkAlsaSinkPluginTypes::WriteBufferToAlsaCallbackFunc callback)
{
  _writeToAlsaCallback = callback;
  auto* engine = SoundEngineComponent::GetInstance();
  if (engine != nullptr) {
    engine->GetSpeaker().SetPlaybackCallback( callback );
  }
}


} // PlugIns
} // AudioEngine
} // Anki
