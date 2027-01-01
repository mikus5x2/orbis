#include "orbis.h"

#define STB_IMAGE_IMPLEMENTATION
#include "third_party/stb/stb_image.h"

namespace orbis
{
	Image loadImage(const char* path)
	{
		if (!path)
			return {};

		int width = 0;
		int height = 0;
		int channels = 0;
		stbi_uc* decoded = stbi_load(path, &width, &height, &channels, 4);
		if (!decoded)
			return {};

		Image image;
		image.width = static_cast<std::uint32_t>(width);
		image.height = static_cast<std::uint32_t>(height);
		image.pixels.assign(decoded, decoded + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
		stbi_image_free(decoded);
		return image;
	}
}
 