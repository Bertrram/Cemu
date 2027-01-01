#pragma once

class LatteTexture;
struct LatteTextureLoaderCtx;

// Shows a launcher's button pictures in place of the title's own, so that a prompt names the button or key the player
// really has to press. They can change while the title runs, and last until it ends. See ButtonIconSet.h for the file.
namespace ButtonIcons
{
	// these can be called from any thread and take effect as the current frame ends
	bool Show(const fs::path& file); // false when the file can't be read or isn't a set of button icons
	void ShowOwn(); // also ends what Save still waits for

	// Saves the title's own textures with these hashes (ButtonIconSet::Hash of the first level), for the launcher to paint
	// its buttons in: each once, as soon as the title has loaded it. Replaces what an earlier call still waits for,
	// and gives up after half an hour, as every texture has to be looked at meanwhile.
	// The file is <hash>.tex, all numbers u32 and little-endian:
	//   "OTEX", version (1), width, height, hardware format, hardware tiling, swizzle, number of mips with the first level,
	//   image size, mip size, then the image and the mips as they lie in the title's memory
	void Save(const fs::path& folder, std::unordered_set<uint64> hashes);

	struct Status
	{
		bool showing;
		uint32 textures; // how many textures were replaced since the set was shown
		uint32 waiting;	 // how many textures are still to be saved
		uint32 failed;	 // how many of those last asked for couldn't be written
	};
	Status GetStatus();

	// the rest belongs to the Latte thread
	void ReplaceInput(const LatteTexture* texture, LatteTextureLoaderCtx& loader, uint32 sliceIndex, uint32 mipIndex);
	void NotifyFrameEnd();
	void Shutdown();
} // namespace ButtonIcons
