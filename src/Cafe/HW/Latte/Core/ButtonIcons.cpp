#include "Cafe/HW/Latte/Core/ButtonIcons.h"
#include "Cafe/HW/Latte/Core/ButtonIconSet.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteTextureLoader.h"
#include "Common/FileStream.h"

void LatteTextureLoader_begin(LatteTextureLoaderCtx* textureLoader, uint32 sliceIndex, uint32 mipIndex, MPTR physImagePtr, MPTR physMipPtr, Latte::E_GX2SURFFMT format, Latte::E_DIM dim, uint32 width, uint32 height, uint32 depth, uint32 mipLevels, uint32 pitch, Latte::E_HWTILEMODE tileMode, uint32 swizzle);

namespace ButtonIcons
{
	constexpr uint64 MAX_SET_SIZE = 64 * 1024 * 1024;
	constexpr sint32 MAX_SAVED_LEVEL = 4 * 1024 * 1024; // larger ones are no button pictures and aren't worth the time to hash
	constexpr std::chrono::minutes SAVE_WITHIN{30}; // every texture is hashed while one is waited for, and another edition may never load it

	struct SaveRequest
	{
		fs::path folder;
		std::unordered_set<uint64> hashes;
		std::chrono::steady_clock::time_point until;
	};

	// what another thread asked for, waiting for the end of the frame
	static std::mutex s_requestMutex;
	static std::atomic_bool s_hasRequest{false};
	static std::optional<std::shared_ptr<const ButtonIconSet>> s_requestedSet;
	static std::optional<SaveRequest> s_requestedSave;

	static std::atomic_bool s_showing{false};
	static std::atomic_uint32_t s_textureCount{0};
	static std::atomic_uint32_t s_waitingCount{0};
	static std::atomic_uint32_t s_failedCount{0};

	// the rest is only touched by the Latte thread
	static std::shared_ptr<const ButtonIconSet> s_set;
	static SaveRequest s_save;

	// a texture's first level is always loaded before its others, and that is the one it is known by
	static const LatteTexture* s_lastTexture;
	static const ButtonIconSet::Texture* s_lastMatch;

	bool Show(const fs::path& file)
	{
		std::error_code ec;
		if (!fs::is_regular_file(file, ec))
			return false;
		std::unique_ptr<FileStream> stream(FileStream::openFile2(file));
		if (!stream)
			return false;
		const uint64 size = stream->GetSize();
		if (size > MAX_SET_SIZE)
			return false;
		std::vector<uint8> data(size);
		if (stream->readData(data.data(), (uint32)size) != size)
			return false;
		auto set = std::make_shared<ButtonIconSet>();
		if (!set->Parse(data))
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
		s_requestedSave = SaveRequest{}; // an empty one ends what is waited for
		s_hasRequest = true;
	}

	void Save(const fs::path& folder, std::unordered_set<uint64> hashes)
	{
		std::scoped_lock lock(s_requestMutex);
		s_requestedSave = SaveRequest{folder, std::move(hashes), std::chrono::steady_clock::now() + SAVE_WITHIN};
		s_hasRequest = true;
	}

	Status GetStatus()
	{
		std::scoped_lock lock(s_requestMutex);
		if (s_requestedSave)
			return {s_showing, s_textureCount, (uint32)s_requestedSave->hashes.size(), 0};
		return {s_showing, s_textureCount, s_waitingCount, s_failedCount};
	}

	static LatteTextureLoaderCtx GetLevel(const LatteTexture* texture, uint32 mipIndex)
	{
		LatteTextureLoaderCtx level{};
		LatteTextureLoader_begin(&level, 0, mipIndex, texture->physAddress, texture->physMipAddress, texture->format, texture->dim, texture->width, texture->height, texture->depth, texture->mipLevels, texture->pitch, texture->tileMode, texture->swizzle);
		return level;
	}

	static void SaveIfWanted(const LatteTexture* texture, const LatteTextureLoaderCtx& firstLevel)
	{
		if (firstLevel.maxOffsetOutdated > MAX_SAVED_LEVEL)
			return;
		const uint64 hash = ButtonIconSet::Hash(firstLevel.inputData, firstLevel.maxOffsetOutdated);
		if (s_save.hashes.erase(hash) == 0)
			return;

		const std::span<const uint8> image(firstLevel.inputData, firstLevel.maxOffsetOutdated);
		std::vector<uint8> mips;
		for (sint32 mipIndex = 1; mipIndex < texture->mipLevels; mipIndex++)
		{
			const LatteTextureLoaderCtx level = GetLevel(texture, mipIndex);
			mips.resize(std::max<size_t>(mips.size(), (size_t)level.levelOffset + level.maxOffsetOutdated));
			std::memcpy(mips.data() + level.levelOffset, level.inputData, level.maxOffsetOutdated);
		}

		const std::array<uint32, 10> header{0x5845544F, 1, (uint32)texture->width, (uint32)texture->height, (uint32)Latte::GetHWFormat(texture->format), (uint32)texture->tileMode,
											texture->swizzle & 0x700, (uint32)texture->mipLevels, (uint32)image.size(), (uint32)mips.size()};
		std::vector<uint8> file((const uint8*)header.data(), (const uint8*)(header.data() + header.size()));
		file.insert(file.end(), image.begin(), image.end());
		file.insert(file.end(), mips.begin(), mips.end());
		if (!FileStream::WriteFileAtomic(s_save.folder / fmt::format("{:016x}.tex", hash), file))
		{
			// not tried again, as that would be at every load. The launcher sees it in the status and can ask again
			s_failedCount++;
			cemuLog_log(LogType::Force, "Button icons: cannot save texture {:016x}", hash);
		}
		s_waitingCount = (uint32)s_save.hashes.size();
	}

	void ReplaceInput(const LatteTexture* texture, LatteTextureLoaderCtx& loader, uint32 sliceIndex, uint32 mipIndex)
	{
		if (!s_set && s_save.hashes.empty()) [[likely]]
			return;
		if (mipIndex == 0)
		{
			s_lastTexture = texture;
			s_lastMatch = nullptr;
			if (texture->dim != Latte::E_DIM::DIM_2D || sliceIndex != 0 || texture->isDepth || loader.physAddress == MPTR_NULL)
				return;
			if (!s_save.hashes.empty())
				SaveIfWanted(texture, loader);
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
		if (s_lastTexture != texture || !s_lastMatch)
			return;
		if ((size_t)loader.levelOffset + loader.maxOffsetOutdated <= s_lastMatch->mips.size())
			loader.inputData = const_cast<uint8*>(s_lastMatch->mips.data()) + loader.levelOffset;
	}

	static void HandleRequest()
	{
		std::optional<std::shared_ptr<const ButtonIconSet>> set;
		std::optional<SaveRequest> save;
		{
			std::scoped_lock lock(s_requestMutex);
			set = std::exchange(s_requestedSet, std::nullopt);
			save = std::exchange(s_requestedSave, std::nullopt);
			s_hasRequest = false;
			if (save)
			{
				s_save = std::move(*save);
				s_waitingCount = (uint32)s_save.hashes.size();
				s_failedCount = 0;
			}
		}
		const std::shared_ptr<const ButtonIconSet> before = s_set;
		if (set)
		{
			s_set = *set;
			s_lastTexture = nullptr;
			s_lastMatch = nullptr;
			s_textureCount = 0;
			s_showing = s_set != nullptr;
		}

		// what the title has loaded already
		for (LatteTexture* texture : LatteTexture::GetAllTextures())
		{
			if (!texture || !texture->isDataDefined || texture->isUpdatedOnGPU || texture->isDepth || texture->dim != Latte::E_DIM::DIM_2D || texture->physAddress == MPTR_NULL)
				continue;
			if (save && !s_save.hashes.empty())
				SaveIfWanted(texture, GetLevel(texture, 0));
			const auto isIn = [&](const auto& icons) { return icons && icons->WantsTexture(texture->width, texture->height, (uint32)Latte::GetHWFormat(texture->format)); };
			if (set && (isIn(before) || isIn(s_set)))
				LatteTexture_ReloadData(texture);
		}
	}

	void NotifyFrameEnd()
	{
		if (s_hasRequest)
			HandleRequest();
		if (!s_save.hashes.empty() && std::chrono::steady_clock::now() >= s_save.until)
		{
			cemuLog_log(LogType::Force, "Button icons: {} of the textures asked for were never loaded", s_save.hashes.size());
			s_save = {};
			s_waitingCount = 0;
		}
	}

	void Shutdown()
	{
		std::scoped_lock lock(s_requestMutex);
		s_requestedSet.reset();
		s_requestedSave.reset();
		s_hasRequest = false;
		s_set.reset();
		s_save = {};
		s_lastTexture = nullptr;
		s_lastMatch = nullptr;
		s_showing = false;
		s_textureCount = 0;
		s_waitingCount = 0;
		s_failedCount = 0;
	}
} // namespace ButtonIcons
