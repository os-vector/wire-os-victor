#ifndef _KROTOS_TYPES_H_
#define _KROTOS_TYPES_H_

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <new>

using AkUInt8 = uint8_t;
using AkUInt16 = uint16_t;
using AkInt32 = int32_t;
using AkUInt32 = uint32_t;
using AkReal32 = float;

#define AK_ALIGN_DMA
#define AKASSERT(condition) assert(condition)
#define AK_STANDARD_MAX_NUM_CHANNELS 8

enum AKRESULT
{
	AK_NoMoreData = 17,
	AK_DataReady = 45
};

namespace AK
{
	class IAkPluginMemAlloc
	{
	public:
		virtual ~IAkPluginMemAlloc() {}
		virtual void* Malloc(size_t size) = 0;
		virtual void Free(void* memory) = 0;
	};
}

#define AK_PLUGIN_ALLOC(allocator, size) (allocator)->Malloc(size)
#define AK_PLUGIN_FREE(allocator, memory) (allocator)->Free(memory)
#define AK_PLUGIN_NEW(allocator, what) new (allocator) what

inline void* operator new(size_t size, AK::IAkPluginMemAlloc* allocator) noexcept
{
	return allocator->Malloc(size);
}

inline void operator delete(void*, AK::IAkPluginMemAlloc*) noexcept {}

template <class T>
void AK_PLUGIN_DELETE(AK::IAkPluginMemAlloc* allocator, T* object)
{
	if (object) {
		object->~T();
		allocator->Free(object);
	}
}

class AkAudioBuffer
{
public:
	void AttachMono(float* samples, AkUInt16 frames)
	{
		m_samples = samples;
		m_maxFrames = frames;
		uValidFrames = frames;
	}

	AkUInt32 NumChannels() const { return 1; }
	float* GetChannel(AkUInt32) { return m_samples; }
	AkUInt16 MaxFrames() const { return m_maxFrames; }

	AKRESULT eState = AK_DataReady;
	AkUInt16 uValidFrames = 0;

private:
	float* m_samples = nullptr;
	AkUInt16 m_maxFrames = 0;
};

#endif // _KROTOS_TYPES_H_
