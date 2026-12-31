/*
 * File: audioEngineConfigDefines.h
 *
 * Author: Jordan Rivas
 * Created: 7/7/16
 *
 * Description: Setup Audio Engine Types
 *
 * Copyright: Anki, Inc. 2016
 *
 */

#ifndef __Audio_AudioEngineConfigDefines_h
#define __Audio_AudioEngineConfigDefines_h

#include "audioEngine/audioExport.h"
#include "audioEngine/audioTypes.h"
#include <functional>
#include <cassert>
#include <string>


namespace Anki {
namespace AudioEngine {

struct AUDIOENGINE_EXPORT SetupConfig
{
  // File Details
  std::string assetFilePath;
  std::string writeFilePath;

  // Thread config
  struct ThreadProperties
  {
    enum { kInvalidPriority = UINT_MAX };
    enum { kInvalidAffinityMask  = 0 };

    int         priority      = kInvalidPriority;
    AudioUInt32 affinityMask  = kInvalidAffinityMask;

    void SetAffinityMaskCpuId(AudioUInt16 cpuId)
    {
      // Acceptable Cpu Id [0, 31]
      assert( cpuId < (sizeof(affinityMask) * 8) );
      affinityMask |= 1 << cpuId;
    }
    void ClearAffinityMaskCpuId() { affinityMask = kInvalidAffinityMask; }
  };

  ThreadProperties threadLowEngine;
};
  
enum class AUDIOENGINE_EXPORT ErrorLevel : uint32_t
{
  None    = 0,
  Message = 1 << 0,
  Error   = 1 << 1,  
  All     = Message | Error
};
  
using LogCallbackFunc = std::function<void( uint32_t akErrorCode,
                                            const char* errorMessage,
                                            ErrorLevel errorLevel,
                                            AudioPlayingId playingId,
                                            AudioGameObject gameObjectId )>;

} // AudioEngine
} // Anki


#endif /* __Audio_AudioEngineConfigDefines_h */
