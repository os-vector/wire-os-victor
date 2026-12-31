/*
 * File: StreamingWaveDataInstance.cpp
 *
 * Author: Jordan Rivas
 * Created: 07/17/18
 *
 * Description: This class is used to cache and pass audio PCM data from producer to a consumer (Streaming Wave Portal
 *              Plugin). The producer appends either a AudioDataStream or StandardWaveDataContainer to the back of the
 *              queue while the consumer uses the data and pops them off the queue.  When the producer is done appending
 *              data it must call DoneProducingData() to notify the consumer the stream is complete.
 *
 * Note: This currently only supports single channel data
 *
 * Copyright: Anki, Inc. 2018
 *
 */


#include "audioEngine/audioTools/streamingWaveDataInstance.h"
#include "audioEngine/audioTools/standardWaveDataContainer.h"
#include "util/logging/logging.h"
#include <algorithm>
#include <cstring>


// Compile Out
#ifndef EXCLUDE_ANKI_AUDIO_LIBS
#define USE_AUDIO_ENGINE 1
#else
#define USE_AUDIO_ENGINE 0
#endif

namespace Anki {
namespace AudioEngine {

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
StreamingWaveDataInstance::StreamingWaveDataInstance()
: _audioDataQueue()
{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool StreamingWaveDataInstance::AppendAudioDataStream( PlugIns::AudioDataStream&& audioDataStream )
{
  // If this is the first data, set channels and sample rate to match.
  // Otherwise, make sure channel and sample rate do not change.
  if (_numberOfFramesReceived == 0) {
    _numberOfChannels = audioDataStream.numberOfChannels;
    _sampleRate = audioDataStream.sampleRate;
  } else if (audioDataStream.numberOfChannels != _numberOfChannels) {
    LOG_ERROR("StreamingWaveDataInstance.AppendAudioDataStream.InvalidNumberOfChannels",
      "Expected %d but got %d", _numberOfChannels, audioDataStream.numberOfChannels);
    return false;
  } else if (audioDataStream.sampleRate != _sampleRate) {
    LOG_ERROR("StreamingWaveDataInstance.AppendAudioDataStream.InvalidSampleRate",
      "Expected %d but got %d", _sampleRate, audioDataStream.sampleRate);
    return false;
  }

  // Track how many frames have been added to stream
  _numberOfFramesReceived += (audioDataStream.bufferSize / _numberOfChannels);

  std::lock_guard<std::mutex> lock(_lock);
  _audioDataQueue.push( std::move(audioDataStream) );
  return true;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool StreamingWaveDataInstance::AppendStandardWaveData( StandardWaveDataContainer&& audioData )
{
  bool success = false;
#if USE_AUDIO_ENGINE
  using AudioDataStream = PlugIns::AudioDataStream;
  AudioDataStream dataStream = AudioDataStream( audioData.sampleRate,
                                                audioData.numberOfChannels,
                                                audioData.ApproximateDuration_ms(),
                                                static_cast<uint32_t>(audioData.bufferSize),
                                                std::unique_ptr<float[]>(audioData.audioBuffer) );
  success = AppendAudioDataStream( std::move(dataStream) );
  audioData.ReleaseAudioDataOwnership();
#endif
  return success;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void StreamingWaveDataInstance::UpdateCurrentStream()
{
  std::lock_guard<std::mutex> lock(_lock);
  if ( _audioDataQueue.empty() ) {
    _bufferState = _isReceivingData ? BufferState::Waiting : BufferState::Completed;
  }
  else {
    _currentStream = &_audioDataQueue.front();
    _playheadIdx = 0;
    _bufferState = BufferState::HasData;
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool StreamingWaveDataInstance::CheckCurrentStreamState()
{
  if ( _currentStream->bufferSize <= _playheadIdx ) {
    // Pop current frame
    {
      std::lock_guard<std::mutex> lock(_lock);
      // Sanity check, still current stream
      ASSERT_NAMED(_currentStream == &_audioDataQueue.front(),
                   "StreamingWaveDataInstance.CheckCurrentStreamState.ValidateCurrentStream");
      _currentStream = nullptr;
      _audioDataQueue.pop();
    }
    UpdateCurrentStream();
    return (_bufferState == BufferState::HasData); // If there is no data return false
  }
  return true;
}

size_t StreamingWaveDataInstance::ReadSamples( float* samples, size_t count, bool& isDone )
{
  if ( _bufferState == BufferState::Waiting ) {
    UpdateCurrentStream();
  }
  size_t samplesRead = 0;
  while ( samplesRead < count && _bufferState == BufferState::HasData ) {
    const size_t length = std::min<size_t>( count - samplesRead, _currentStream->bufferSize - _playheadIdx );
    memcpy( samples + samplesRead, _currentStream->audioBuffer.get() + _playheadIdx, length * sizeof( float ) );
    _playheadIdx += length;
    _numberOfFramesPlayed += length;
    samplesRead += length;
    CheckCurrentStreamState();
  }
  if ( _bufferState == BufferState::Waiting ) {
    LOG_WARNING( "StreamingWaveDataInstance.ReadSamples", "No data, stream is starved" );
  }
  isDone = ( _bufferState == BufferState::Completed );
  return samplesRead;
}

} // Audio Engine
} // Anki
