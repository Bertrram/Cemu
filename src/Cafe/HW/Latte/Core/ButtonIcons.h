#pragma once
#include "Cafe/HW/Latte/ISA/LatteReg.h"

class LatteTexture;
struct LatteTextureLoaderCtx;

// Shows a launcher's button pictures and signs in place of the title's own, so that a prompt names the button or key the
// player really has to press. They can change while the title runs. See ButtonIconSet.h for the file.
namespace ButtonIcons
{
	// these three can be called from any thread and take effect as the current frame ends
	bool Show(const fs::path& file); // false when the file can't be read or isn't a set of button icons
	void ShowOwn();
	void Record(const fs::path& folder); // for finding a title's prompts: saves every texture and small mesh it draws from now on, with a list. An empty path ends it

	struct Status
	{
		bool showing;
		uint32 textures; // how many textures and meshes were replaced since the set was shown
		uint32 meshes;
	};
	Status GetStatus();

	// the rest belongs to the Latte thread
	void ReplaceInput(const LatteTexture* texture, LatteTextureLoaderCtx& loader, uint32 sliceIndex, uint32 mipIndex);

	inline std::atomic_bool g_watchesDraws{false};
	void HandleDraw(uint32 indexCount, MPTR indices, Latte::LATTE_VGT_DMA_INDEX_TYPE::E_INDEX_TYPE indexType, uint32 baseVertex);
	inline void NotifyDraw(uint32 indexCount, MPTR indices, Latte::LATTE_VGT_DMA_INDEX_TYPE::E_INDEX_TYPE indexType, uint32 baseVertex)
	{
		if (g_watchesDraws.load(std::memory_order_relaxed)) [[unlikely]]
			HandleDraw(indexCount, indices, indexType, baseVertex);
	}

	void NotifyFrameEnd();
	void Shutdown();
} // namespace ButtonIcons
