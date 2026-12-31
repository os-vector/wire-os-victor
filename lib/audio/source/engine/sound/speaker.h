#ifndef __AnkiAudio_Speaker_H__
#define __AnkiAudio_Speaker_H__

#include "audioEngine/plugins/akAlsaSinkPluginTypes.h"
#include "util/helpers/noncopyable.h"
#include <atomic>
#include <cstdint>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

typedef struct _snd_pcm snd_pcm_t;

namespace Anki {
namespace AudioEngine {

class Speaker : private Util::noncopyable {
public:
  using RenderFunc = std::function<bool( float* samples )>;
  using PlaybackFunc = PlugIns::AkAlsaSinkPluginTypes::WriteBufferToAlsaCallbackFunc;

  ~Speaker();

  bool Start( RenderFunc&& render, uint32_t affinityMask );
  void Stop();

  bool IsUsingSpeaker() const { return _isUsingSpeaker; }
  uint32_t GetLatency_ms() const { return _latency_ms; }
  uint64_t GetLastAudibleTime_ms() const { return _lastAudibleTime_ms; }
  void SetPlaybackCallback( const PlaybackFunc& callback );

  bool StartCapture( const std::string& path );
  bool StopCapture();

private:
  bool Open();
  void Close();
  void Run();
  void RenderBlock( int16_t* samples );

  RenderFunc _render;
  std::thread _thread;
  std::atomic<bool> _isRunning{ false };
  std::atomic<bool> _isUsingSpeaker{ false };
  std::atomic<uint32_t> _latency_ms{ 0 };
  std::atomic<uint64_t> _lastAudibleTime_ms{ 0 };

  std::mutex _callbackMutex;
  PlaybackFunc _playbackCallback;
  PlugIns::AkAlsaSinkPluginTypes::AudioChunk _chunk;
  size_t _chunkSize = 0;
  bool _chunkHasData = false;

  std::mutex _captureMutex;
  std::ofstream _capture;

#ifdef STANDALONE_SIM
  int _socket = -1;
#else
  snd_pcm_t* _pcm = nullptr;
#endif
};

} // AudioEngine
} // Anki

#endif // __AnkiAudio_Speaker_H__
