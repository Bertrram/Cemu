#pragma once
#include "Cafe/HW/Latte/ISA/LatteReg.h"

// Tells a launcher whether the title is drawing certain meshes right now, so that it knows which screen is up. The launcher
// brings the list, and a mesh is known by its indices alone, so nothing here belongs to a title.
// Costs one check of a flag in each draw while nothing is watched for, and one bit more while something is.
namespace DrawWatch
{
	constexpr uint32 MAX_INDEX_COUNT = 0xFFFF;

	struct Mesh
	{
		uint32 number; // the launcher's own, and what it gets back. Several meshes can share one
		uint32 indexCount;
		uint64 hash; // ButtonIconSet::Hash of the 16 bit indices as they lie in the title's memory
	};

	// these can be called from any thread. Watch takes effect as the current frame ends, replaces what an earlier call
	// watches for and lasts until the title ends. An empty list ends it
	void Watch(std::vector<Mesh> meshes);
	std::optional<std::set<uint32>> GetSeen(); // the numbers drawn in the last few frames, and nothing when none are watched for

	// the rest belongs to the Latte thread
	extern bool g_isWatching;
	void CheckDraw(uint32 indexCount, MPTR indices, Latte::LATTE_VGT_DMA_INDEX_TYPE::E_INDEX_TYPE indexType);
	inline void NotifyDraw(uint32 indexCount, MPTR indices, Latte::LATTE_VGT_DMA_INDEX_TYPE::E_INDEX_TYPE indexType)
	{
		if (g_isWatching) [[unlikely]]
			CheckDraw(indexCount, indices, indexType);
	}
	void NotifyFrameEnd();
	void Shutdown();
} // namespace DrawWatch
