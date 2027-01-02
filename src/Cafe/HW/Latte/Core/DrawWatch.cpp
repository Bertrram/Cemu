#include "Cafe/HW/Latte/Core/DrawWatch.h"
#include "Cafe/HW/Latte/Core/ButtonIconSet.h"

namespace DrawWatch
{
	// counted in frames and not in time, as the last picture stays up for as long as the title draws no new one
	constexpr uint64 RECENT_FRAMES = 4;

	static std::mutex s_mutex;
	static std::atomic_bool s_hasRequest{false};
	static std::optional<std::vector<Mesh>> s_request;
	static bool s_isAnswering = false;
	static uint64 s_frame = 0;
	static std::map<uint32, uint64> s_lastSeen; // by number, the frame it was last drawn in

	// the rest is only touched by the Latte thread
	bool g_isWatching = false;
	static std::vector<Mesh> s_meshes;
	static std::bitset<MAX_INDEX_COUNT + 1> s_wantedCounts; // so that nearly every draw is let go without a look at the list
	static std::set<uint32> s_seenInFrame;

	void Watch(std::vector<Mesh> meshes)
	{
		std::scoped_lock lock(s_mutex);
		s_isAnswering = !meshes.empty();
		s_lastSeen.clear();
		s_request = std::move(meshes);
		s_hasRequest = true;
	}

	std::optional<std::set<uint32>> GetSeen()
	{
		std::scoped_lock lock(s_mutex);
		if (!s_isAnswering)
			return std::nullopt;
		std::set<uint32> seen;
		for (const auto& [number, frame] : s_lastSeen)
		{
			if (s_frame - frame < RECENT_FRAMES)
				seen.insert(number);
		}
		return seen;
	}

	void CheckDraw(uint32 indexCount, MPTR indices, Latte::LATTE_VGT_DMA_INDEX_TYPE::E_INDEX_TYPE indexType)
	{
		if (indexCount > MAX_INDEX_COUNT || !s_wantedCounts[indexCount] || indexType != Latte::LATTE_VGT_DMA_INDEX_TYPE::E_INDEX_TYPE::U16_BE)
			return;
		std::optional<uint64> hash;
		for (const Mesh& mesh : s_meshes)
		{
			if (mesh.indexCount != indexCount || s_seenInFrame.contains(mesh.number))
				continue;
			if (!hash)
				hash = ButtonIconSet::Hash(memory_getPointerFromPhysicalOffset(indices), (size_t)indexCount * sizeof(uint16));
			if (mesh.hash == *hash)
				s_seenInFrame.insert(mesh.number);
		}
	}

	void NotifyFrameEnd()
	{
		if (!g_isWatching && !s_hasRequest) [[likely]]
			return;
		std::scoped_lock lock(s_mutex);
		if (s_request)
		{
			s_meshes = std::move(*s_request);
			s_request.reset();
			s_hasRequest = false;
			s_wantedCounts.reset();
			for (const Mesh& mesh : s_meshes)
				s_wantedCounts.set(mesh.indexCount);
			g_isWatching = !s_meshes.empty();
			s_seenInFrame.clear(); // found by the list before
		}
		s_frame++;
		for (const uint32 number : s_seenInFrame)
			s_lastSeen[number] = s_frame;
		s_seenInFrame.clear();
	}

	void Shutdown()
	{
		std::scoped_lock lock(s_mutex);
		s_request.reset();
		s_hasRequest = false;
		s_isAnswering = false;
		s_lastSeen.clear();
		g_isWatching = false;
		s_meshes.clear();
		s_wantedCounts.reset();
		s_seenInFrame.clear();
	}
} // namespace DrawWatch
