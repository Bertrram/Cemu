#pragma once
#include <cstdint>
#include <cstring>
#include <bit>
#include <span>
#include <string>
#include <vector>

// A set of button pictures and signs to show in place of a title's own. A launcher makes the file on the player's PC from
// their own copy of the title. A picture or sign is known by what it holds, never by its address, so nothing here
// belongs to a title. Only plain C++, so the launcher's side can be tested against it without the rest of Cemu.
//
// All numbers are little-endian:
//   "OICN", u32 version (1), u32 number of textures, u32 number of meshes
//   texture: u32 width, u32 height, u32 hardware format, u32 image size, u32 mip size, u64 hash of the title's image,
//            the new image and the new mips, both tiled as the title's own
//   mesh:    u32 number of indices drawn, u32 number of blocks, then for each block
//            u32 vertex buffer (or INDEX_BLOCK), u32 size, u64 hash of the title's block, the new block
struct ButtonIconSet
{
	static constexpr uint32_t VERSION = 1;
	static constexpr uint32_t INDEX_BLOCK = 0xFFFFFFFF;
	static constexpr uint32_t MAX_ENTRIES = 1024;
	static constexpr uint32_t MAX_BLOCKS = 17; // 16 vertex buffers and the indices

	struct Texture
	{
		uint32_t width;
		uint32_t height;
		uint32_t format;
		uint64_t hash;
		std::vector<uint8_t> image;
		std::vector<uint8_t> mips;
	};

	struct Block
	{
		uint32_t buffer;
		uint64_t hash;
		std::vector<uint8_t> data;
	};

	struct Mesh
	{
		uint32_t indexCount;
		std::vector<Block> blocks;
	};

	std::vector<Texture> textures;
	std::vector<Mesh> meshes;

	static uint64_t Hash(const void* data, size_t size)
	{
		constexpr uint64_t PRIME = 0x9E3779B97F4A7C15ull;
		const uint8_t* bytes = (const uint8_t*)data;
		uint64_t hash = size * PRIME;
		for (; size >= 8; size -= 8, bytes += 8)
		{
			uint64_t word;
			std::memcpy(&word, bytes, 8);
			hash = std::rotl(hash ^ word, 29) * PRIME;
		}
		for (; size != 0; size--, bytes++)
			hash = std::rotl(hash ^ *bytes, 29) * PRIME;
		return hash ^ (hash >> 32);
	}

	bool WantsTexture(uint32_t width, uint32_t height, uint32_t format) const
	{
		for (const Texture& texture : textures)
		{
			if (texture.width == width && texture.height == height && texture.format == format)
				return true;
		}
		return false;
	}

	// image is the title's whole first level as it lies in memory
	const Texture* FindTexture(uint32_t width, uint32_t height, uint32_t format, const void* image, size_t imageSize) const
	{
		if (!WantsTexture(width, height, format))
			return nullptr;
		const uint64_t hash = Hash(image, imageSize);
		for (const Texture& texture : textures)
		{
			if (texture.width == width && texture.height == height && texture.format == format && texture.image.size() == imageSize && texture.hash == hash)
				return &texture;
		}
		return nullptr;
	}

	// false when the file isn't whole and well-formed, and then nothing in this set is usable
	bool Parse(std::span<const uint8_t> file)
	{
		Reader reader{file};
		if (reader.U32() != 0x4E43494F || reader.U32() != VERSION)
			return false;
		const uint32_t textureCount = reader.U32();
		const uint32_t meshCount = reader.U32();
		if (textureCount > MAX_ENTRIES || meshCount > MAX_ENTRIES)
			return false;
		for (uint32_t i = 0; i < textureCount && reader.ok; i++)
		{
			Texture& texture = textures.emplace_back();
			texture.width = reader.U32();
			texture.height = reader.U32();
			texture.format = reader.U32();
			const uint32_t imageSize = reader.U32();
			const uint32_t mipSize = reader.U32();
			texture.hash = reader.U64();
			texture.image = reader.Bytes(imageSize);
			texture.mips = reader.Bytes(mipSize);
		}
		for (uint32_t i = 0; i < meshCount && reader.ok; i++)
		{
			Mesh& mesh = meshes.emplace_back();
			mesh.indexCount = reader.U32();
			const uint32_t blockCount = reader.U32();
			if (blockCount == 0 || blockCount > MAX_BLOCKS)
				return false;
			for (uint32_t b = 0; b < blockCount && reader.ok; b++)
			{
				Block& block = mesh.blocks.emplace_back();
				block.buffer = reader.U32();
				if (block.buffer != INDEX_BLOCK && block.buffer >= 16)
					return false;
				const uint32_t size = reader.U32();
				block.hash = reader.U64();
				block.data = reader.Bytes(size);
			}
		}
		return reader.ok && reader.rest.empty();
	}

private:
	struct Reader
	{
		std::span<const uint8_t> rest;
		bool ok = true;

		std::vector<uint8_t> Bytes(size_t size)
		{
			if (!ok || rest.size() < size)
			{
				ok = false;
				return {};
			}
			std::vector<uint8_t> bytes(rest.begin(), rest.begin() + size);
			rest = rest.subspan(size);
			return bytes;
		}

		uint64_t Number(size_t size)
		{
			uint64_t value = 0;
			const std::vector<uint8_t> bytes = Bytes(size);
			for (size_t i = 0; i < bytes.size(); i++)
				value |= (uint64_t)bytes[i] << (i * 8);
			return value;
		}

		uint32_t U32() { return (uint32_t)Number(4); }
		uint64_t U64() { return Number(8); }
	};
};
