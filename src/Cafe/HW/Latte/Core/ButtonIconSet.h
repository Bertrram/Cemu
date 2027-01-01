#pragma once
#include <cstdint>
#include <cstring>
#include <bit>
#include <span>
#include <vector>

// A set of button pictures to show in place of a title's own. A launcher makes the file on the player's PC from their own
// copy of the title. A picture is known by what it holds, never by its address, so nothing here belongs to a title.
// Only plain C++, so the launcher's side can be tested against it without the rest of Cemu.
//
// All numbers are little-endian:
//   "OICN", u32 version (1), u32 number of textures, u32 0
//   texture: u32 width, u32 height, u32 hardware format, u32 image size, u32 mip size, u64 hash of the title's image,
//            the new image and the new mips, both tiled as the title's own
struct ButtonIconSet
{
	static constexpr uint32_t MAGIC = 0x4E43494F;
	static constexpr uint32_t VERSION = 1;
	static constexpr uint32_t MAX_TEXTURES = 1024;

	struct Texture
	{
		uint32_t width;
		uint32_t height;
		uint32_t format;
		uint64_t hash;
		std::vector<uint8_t> image;
		std::vector<uint8_t> mips;
	};

	std::vector<Texture> textures;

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

	// image is the title's whole first level as it lies in memory. A new image of another size is never given back, as the
	// loader reads as much of it as of the title's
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
		if (reader.Number<uint32_t>() != MAGIC || reader.Number<uint32_t>() != VERSION)
			return false;
		const uint32_t textureCount = reader.Number<uint32_t>();
		if (textureCount > MAX_TEXTURES || reader.Number<uint32_t>() != 0)
			return false;
		for (uint32_t i = 0; i < textureCount && reader.ok; i++)
		{
			Texture& texture = textures.emplace_back();
			texture.width = reader.Number<uint32_t>();
			texture.height = reader.Number<uint32_t>();
			texture.format = reader.Number<uint32_t>();
			const uint32_t imageSize = reader.Number<uint32_t>();
			const uint32_t mipSize = reader.Number<uint32_t>();
			texture.hash = reader.Number<uint64_t>();
			texture.image = reader.Bytes(imageSize);
			texture.mips = reader.Bytes(mipSize);
		}
		return reader.ok && reader.rest.empty();
	}

private:
	// once something is missing, ok stays false and all further numbers are 0
	struct Reader
	{
		std::span<const uint8_t> rest;
		bool ok = true;

		std::span<const uint8_t> Take(size_t size)
		{
			ok = ok && size <= rest.size();
			if (!ok)
				return {};
			const auto taken = rest.first(size);
			rest = rest.subspan(size);
			return taken;
		}

		std::vector<uint8_t> Bytes(size_t size)
		{
			const auto taken = Take(size);
			return {taken.begin(), taken.end()};
		}

		template<typename T>
		T Number()
		{
			T value = 0;
			const auto taken = Take(sizeof(T));
			for (size_t i = 0; i < taken.size(); i++)
				value |= (T)taken[i] << (i * 8);
			return value;
		}
	};
};
