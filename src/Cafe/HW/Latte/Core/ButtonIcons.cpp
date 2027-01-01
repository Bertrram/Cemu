#include "Cafe/HW/Latte/Core/ButtonIcons.h"
#include "Cafe/HW/Latte/Core/ButtonIconSet.h"
#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteBufferCache.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/HW/Latte/Core/LatteIndices.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/Core/LatteTextureLoader.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Common/FileStream.h"

namespace ButtonIcons
{
	constexpr uint32 MAX_RECORDED_INDICES = 6000;
	constexpr uint32 MAX_RECORDED_VERTICES = 4096;
	constexpr uint32 MAX_RECORDED_LEVEL = 4 * 1024 * 1024;
	constexpr size_t MAX_RECORDS = 20000;
	constexpr size_t MAX_SET_SIZE = 64 * 1024 * 1024;

	// what another thread asked for, waiting for the end of the frame
	static std::mutex s_requestMutex;
	static std::atomic_bool s_hasRequest{false};
	static std::optional<std::shared_ptr<const ButtonIconSet>> s_requestedSet;
	static std::optional<fs::path> s_requestedRecording;

	static std::atomic_bool s_showing{false};
	static std::atomic_uint32_t s_textureCount{0};
	static std::atomic_uint32_t s_meshCount{0};

	// the rest is only touched by the Latte thread
	static std::shared_ptr<const ButtonIconSet> s_set;

	// a texture's first level is always loaded before its others, and that is the one it is known by
	static const LatteTexture* s_lastTexture;
	static const ButtonIconSet::Texture* s_lastMatch;

	// A mesh has no copy of its own to change as a texture has, so the title's is written over. The title's bytes are kept
	// to be put back, unless it has used the memory for something else by then
	struct Overwrite
	{
		MPTR address;
		std::vector<uint8> original;
		std::vector<uint8> replacement;
	};
	static std::vector<Overwrite> s_waitingOverwrites;
	static std::vector<Overwrite> s_overwrites;

	static fs::path s_recordFolder;
	static std::unique_ptr<FileStream> s_recordList;
	static std::unordered_set<uint64> s_recorded;
	static std::optional<uint64> s_recordedTexture; // the texture whose further levels are still to come

	bool Show(const fs::path& file)
	{
		std::error_code ec;
		if (!fs::is_regular_file(file, ec) || fs::file_size(file, ec) > MAX_SET_SIZE)
			return false;
		const auto data = FileStream::LoadIntoMemory(file);
		if (!data)
			return false;
		auto set = std::make_shared<ButtonIconSet>();
		if (!set->Parse(*data))
			return false;
		std::scoped_lock lock(s_requestMutex);
		s_requestedSet = std::move(set);
		s_hasRequest = true;
		return true;
	}

	void ShowOwn()
	{
		std::scoped_lock lock(s_requestMutex);
		s_requestedSet = nullptr;
		s_hasRequest = true;
	}

	void Record(const fs::path& folder)
	{
		std::scoped_lock lock(s_requestMutex);
		s_requestedRecording = folder;
		s_hasRequest = true;
	}

	Status GetStatus()
	{
		return {s_showing, s_textureCount, s_meshCount};
	}

	static bool IsNewRecord(uint64 hash)
	{
		return s_recorded.size() < MAX_RECORDS && s_recorded.insert(hash).second;
	}

	static void SaveRecord(uint64 hash, std::string_view name, const uint8* data, uint32 size)
	{
		if (std::unique_ptr<FileStream> file(FileStream::createFile2(s_recordFolder / fmt::format("{:016x}-{}.bin", hash, name))); file)
			file->writeData(data, size);
	}

	static void RecordTexture(const LatteTexture* texture, const LatteTextureLoaderCtx& loader)
	{
		const uint32 format = (uint32)Latte::GetHWFormat(texture->format);
		const uint32 size = loader.maxOffsetOutdated;
		const uint64 hash = ButtonIconSet::Hash(loader.inputData, size);
		if (!IsNewRecord(hash))
			return;
		s_recordList->writeLine(fmt::format("texture {}x{} format {:02x} mips {} tiling {} swizzle {:03x} size {} hash {:016x}",
											texture->width, texture->height, format, texture->mipLevels, (uint32)texture->tileMode, texture->swizzle & 0x700, size, hash).c_str());
		if (size > MAX_RECORDED_LEVEL)
			return;
		SaveRecord(hash, "level0", loader.inputData, size);
		s_recordedTexture = hash;
	}

	void ReplaceInput(const LatteTexture* texture, LatteTextureLoaderCtx& loader, uint32 sliceIndex, uint32 mipIndex)
	{
		if (!s_set && !s_recordList) [[likely]]
			return;
		if (mipIndex == 0)
		{
			s_lastTexture = texture;
			s_lastMatch = nullptr;
			s_recordedTexture.reset();
			if (texture->dim != Latte::E_DIM::DIM_2D || sliceIndex != 0 || texture->isDepth || loader.physAddress == MPTR_NULL)
				return;
			if (s_recordList)
				RecordTexture(texture, loader);
			if (!s_set)
				return;
			s_lastMatch = s_set->FindTexture(texture->width, texture->height, (uint32)Latte::GetHWFormat(texture->format), loader.inputData, loader.maxOffsetOutdated);
			if (s_lastMatch)
			{
				loader.inputData = const_cast<uint8*>(s_lastMatch->image.data());
				s_textureCount++;
			}
			return;
		}
		if (s_lastTexture != texture)
			return;
		if (s_recordList && s_recordedTexture)
			SaveRecord(*s_recordedTexture, fmt::format("level{}", mipIndex), loader.inputData, loader.maxOffsetOutdated);
		if (!s_lastMatch)
			return;
		if ((size_t)loader.levelOffset + loader.maxOffsetOutdated <= s_lastMatch->mips.size())
			loader.inputData = const_cast<uint8*>(s_lastMatch->mips.data()) + loader.levelOffset;
	}

	static MPTR GetVertexAddress(uint32 buffer, uint32 baseVertex, uint32& stride)
	{
		const uint32* registers = LatteGPUState.contextRegister + mmSQ_VTX_ATTRIBUTE_BLOCK_START + buffer * 7;
		stride = (registers[2] >> 11) & 0xFFFF;
		return registers[0] == MPTR_NULL ? MPTR_NULL : registers[0] + baseVertex * stride;
	}

	static void RecordMesh(uint32 indexCount, MPTR indices, uint32 baseVertex)
	{
		const LatteFetchShader* fetchShader = LatteSHRC_GetActiveFetchShader();
		if (!fetchShader || indexCount > MAX_RECORDED_INDICES)
			return;
		const uint8* indexData = memory_getPointerFromPhysicalOffset(indices);
		uint32 vertexCount = 0;
		for (uint32 i = 0; i < indexCount; i++)
			vertexCount = std::max<uint32>(vertexCount, (indexData[i * 2] << 8 | indexData[i * 2 + 1]) + 1);
		if (vertexCount > MAX_RECORDED_VERTICES)
			return;
		const uint64 indexHash = ButtonIconSet::Hash(indexData, indexCount * 2);
		if (!IsNewRecord(indexHash))
			return;
		std::string line = fmt::format("mesh indices {} vertices {} hash {:016x}", indexCount, vertexCount, indexHash);
		SaveRecord(indexHash, "indices", indexData, indexCount * 2);
		for (const auto& group : fetchShader->bufferGroups)
		{
			uint32 stride;
			const MPTR address = GetVertexAddress(group.attributeBufferIndex, baseVertex, stride);
			if (address == MPTR_NULL || stride == 0)
				continue;
			const uint8* vertexData = memory_getPointerFromPhysicalOffset(address);
			line += fmt::format(" | buffer {} stride {} hash {:016x}", group.attributeBufferIndex, stride, ButtonIconSet::Hash(vertexData, vertexCount * stride));
			for (sint32 i = 0; i < group.attribCount; i++)
				line += fmt::format(" [{} at {} format {:02x}]", group.attrib[i].semanticId, group.attrib[i].offset, (uint32)group.attrib[i].format);
			SaveRecord(indexHash, fmt::format("buffer{}", group.attributeBufferIndex), vertexData, vertexCount * stride);
		}
		s_recordList->writeLine(line.c_str());
	}

	// asked in every draw with as many indices, so that the mesh is found again after the title has loaded it anew. Once it
	// is written over, its hash is another and it isn't found
	static bool FindBlocks(const ButtonIconSet::Mesh& mesh, MPTR indices, uint32 baseVertex, std::vector<Overwrite>& found)
	{
		for (const ButtonIconSet::Block& block : mesh.blocks)
		{
			uint32 stride;
			const MPTR address = block.buffer == ButtonIconSet::INDEX_BLOCK ? indices : GetVertexAddress(block.buffer, baseVertex, stride);
			if (address == MPTR_NULL)
				return false;
			const uint8* data = memory_getPointerFromPhysicalOffset(address);
			if (ButtonIconSet::Hash(data, block.data.size()) != block.hash)
				return false;
			found.push_back({address, {data, data + block.data.size()}, block.data});
		}
		return true;
	}

	void HandleDraw(uint32 indexCount, MPTR indices, Latte::LATTE_VGT_DMA_INDEX_TYPE::E_INDEX_TYPE indexType, uint32 baseVertex)
	{
		if (indexType != Latte::LATTE_VGT_DMA_INDEX_TYPE::E_INDEX_TYPE::U16_BE)
			return;
		if (s_recordList)
			RecordMesh(indexCount, indices, baseVertex);
		if (!s_set)
			return;
		for (const ButtonIconSet::Mesh& mesh : s_set->meshes)
		{
			if (mesh.indexCount != indexCount)
				continue;
			std::vector<Overwrite> found;
			if (!FindBlocks(mesh, indices, baseVertex, found))
				continue;
			const bool isWaiting = std::ranges::any_of(s_waitingOverwrites, [&](const Overwrite& o) { return o.address == found.front().address; });
			if (!isWaiting)
			{
				s_waitingOverwrites.insert(s_waitingOverwrites.end(), found.begin(), found.end());
				s_meshCount++;
			}
			return;
		}
	}

	static void WriteMemory(MPTR address, const std::vector<uint8>& data)
	{
		uint8* memory = memory_getPointerFromPhysicalOffset(address);
		std::memcpy(memory, data.data(), data.size());
		LatteBufferCache_invalidate(address, (uint32)data.size());
		LatteIndices_invalidate(memory, (uint32)data.size());
	}

	static bool Holds(MPTR address, const std::vector<uint8>& data)
	{
		return std::memcmp(memory_getPointerFromPhysicalOffset(address), data.data(), data.size()) == 0;
	}

	static void ReloadTextures(const auto& wants)
	{
		for (LatteTexture* texture : LatteTexture::GetAllTextures())
		{
			if (!texture || !texture->isDataDefined || texture->isUpdatedOnGPU || texture->isDepth || texture->dim != Latte::E_DIM::DIM_2D)
				continue;
			if (wants(texture->width, texture->height, (uint32)Latte::GetHWFormat(texture->format)))
				LatteTexture_ReloadData(texture);
		}
	}

	static void HandleRequest()
	{
		std::optional<std::shared_ptr<const ButtonIconSet>> set;
		std::optional<fs::path> recording;
		{
			std::scoped_lock lock(s_requestMutex);
			set = std::exchange(s_requestedSet, std::nullopt);
			recording = std::exchange(s_requestedRecording, std::nullopt);
			s_hasRequest = false;
		}
		if (recording)
		{
			s_recorded.clear();
			s_recordedTexture.reset();
			s_recordFolder = *recording;
			s_recordList.reset(s_recordFolder.empty() ? nullptr : FileStream::createFile2(s_recordFolder / "list.txt"));
		}
		if (set)
		{
			for (const Overwrite& overwrite : s_overwrites)
			{
				if (Holds(overwrite.address, overwrite.replacement))
					WriteMemory(overwrite.address, overwrite.original);
			}
			s_overwrites.clear();
			s_waitingOverwrites.clear();
			const std::shared_ptr<const ButtonIconSet> before = std::exchange(s_set, *set);
			s_lastTexture = nullptr;
			s_lastMatch = nullptr;
			s_textureCount = 0;
			s_meshCount = 0;
			s_showing = s_set != nullptr;
			ReloadTextures([&](uint32 width, uint32 height, uint32 format) {
				return (before && before->WantsTexture(width, height, format)) || (s_set && s_set->WantsTexture(width, height, format));
			});
		}
		// what was loaded before the recording began belongs in its list too
		if (recording && s_recordList)
			ReloadTextures([](uint32, uint32, uint32) { return true; });
		g_watchesDraws = s_recordList || (s_set && !s_set->meshes.empty());
	}

	void NotifyFrameEnd()
	{
		// written between frames, as the draws of one pass share their buffers
		for (Overwrite& overwrite : s_waitingOverwrites)
		{
			if (!Holds(overwrite.address, overwrite.original))
				continue;
			WriteMemory(overwrite.address, overwrite.replacement);
			s_overwrites.push_back(std::move(overwrite));
		}
		s_waitingOverwrites.clear();
		if (s_hasRequest)
			HandleRequest();
	}

	void Shutdown()
	{
		std::scoped_lock lock(s_requestMutex);
		s_requestedSet.reset();
		s_requestedRecording.reset();
		s_hasRequest = false;
		s_set.reset();
		s_lastTexture = nullptr;
		s_lastMatch = nullptr;
		s_waitingOverwrites.clear();
		s_overwrites.clear();
		s_recordList.reset();
		s_recorded.clear();
		s_recordedTexture.reset();
		g_watchesDraws = false;
		s_showing = false;
		s_textureCount = 0;
		s_meshCount = 0;
	}
} // namespace ButtonIcons
