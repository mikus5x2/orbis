#include "orbis.h"

#include <algorithm>
#include <memory>

#define STB_IMAGE_IMPLEMENTATION
#include "third_party/stb/stb_image.h"

namespace orbis
{
	Image loadImage(const char* path)
	{
		return loadImage(path, 0);
	}

	Image loadImage(const char* path, std::uint32_t maxSide)
	{
		if (!path)
			return {};

		int width = 0;
		int height = 0;
		std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(
			stbi_load(path, &width, &height, nullptr, 4), stbi_image_free);
		if (!decoded)
			return {};

		const auto w = static_cast<std::uint32_t>(width);
		const auto h = static_cast<std::uint32_t>(height);
		const auto longest = std::max(w, h);
		const auto area = std::uint64_t(w) * h;
		if (!maxSide || maxSide >= longest)
		{
			Image image{ w, h };
			image.pixels.assign(decoded.get(), decoded.get() + area * 4);
			return image;
		}

		const auto scaled = [=](std::uint32_t side)
		{
			const auto rounded = (std::uint64_t(side) * maxSide + longest / 2) / longest;
			return std::max(1u, static_cast<std::uint32_t>(rounded));
		};
		Image image{ scaled(w), scaled(h) };
		image.pixels.resize(std::size_t(image.width) * image.height * 4);
		auto* out = image.pixels.data();
		for (std::uint64_t y = 0; y < image.height; ++y)
		{
			const auto top = y * h;
			const auto bottom = top + h;
			const auto firstRow = top / image.height;
			for (std::uint64_t x = 0; x < image.width; ++x, out += 4)
			{
				const auto left = x * w;
				const auto right = left + w;
				const auto firstColumn = left / image.width;
				std::uint64_t alpha = 0, rgb[3]{};
				for (auto sy = firstRow; sy * image.height < bottom; ++sy)
				{
					const auto dy = std::min(bottom, (sy + 1) * image.height) - std::max(top, sy * image.height);
					const auto* pixel = decoded.get() + (sy * w + firstColumn) * 4;
					for (auto sx = firstColumn; sx * image.width < right; ++sx, pixel += 4)
					{
						const auto dx = std::min(right, (sx + 1) * image.width) - std::max(left, sx * image.width);
						const auto weight = dx * dy * pixel[3];
						alpha += weight;
						for (int c = 0; c < 3; ++c)
							rgb[c] += pixel[c] * weight;
					}
				}
				if (alpha)
					for (int c = 0; c < 3; ++c)
						out[c] = static_cast<std::uint8_t>((rgb[c] + alpha / 2) / alpha);
				out[3] = static_cast<std::uint8_t>((alpha + area / 2) / area);
			}
		}
		return image;
	}
}
