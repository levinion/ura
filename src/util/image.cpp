#include "ura/util/image.hpp"

#include <string>

#if defined(URA_RENDERER_HIERRO)
  #include <vector>
  #include <gdk-pixbuf/gdk-pixbuf.h>
#else
  #include <raylib.h>
#endif

#include "src/internal/wlr_headers.hpp"

namespace ura {

std::optional<ImageData> load_image_rgba(std::string_view path) {
#if defined(URA_RENDERER_HIERRO)
  auto file_name = std::string(path);
  GError* error = nullptr;
  GdkPixbuf* pixbuf = gdk_pixbuf_new_from_file(file_name.c_str(), &error);
  if (!pixbuf) {
    if (error)
      g_error_free(error);
    return {};
  }

  const int width = gdk_pixbuf_get_width(pixbuf);
  const int height = gdk_pixbuf_get_height(pixbuf);
  const int channels = gdk_pixbuf_get_n_channels(pixbuf);
  const int rowstride = gdk_pixbuf_get_rowstride(pixbuf);
  const bool has_alpha = gdk_pixbuf_get_has_alpha(pixbuf);
  const auto* source = gdk_pixbuf_read_pixels(pixbuf);
  if (width <= 0 || height <= 0 || (channels != 3 && channels != 4)) {
    g_object_unref(pixbuf);
    return {};
  }

  ImageData result;
  result.width = width;
  result.height = height;
  result.pixels.resize(
    static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4
  );
  for (int y = 0; y < height; y++) {
    const auto* src = source + static_cast<std::size_t>(y) * rowstride;
    auto* dst = result.pixels.data()
      + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4;
    for (int x = 0; x < width; x++) {
      dst[0] = src[0];
      dst[1] = src[1];
      dst[2] = src[2];
      dst[3] = has_alpha ? src[3] : 255;
      src += channels;
      dst += 4;
    }
  }
  g_object_unref(pixbuf);
  return result;
#else
  auto fileName = std::string(path);
  Image image = LoadImage(fileName.c_str());
  if (!image.data || image.width <= 0 || image.height <= 0) {
    if (image.data)
      UnloadImage(image);
    return {};
  }
  ImageFormat(&image, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);

  ImageData result;
  result.width = image.width;
  result.height = image.height;
  auto size = static_cast<std::size_t>(image.width) * image.height * 4;
  result.pixels.assign(
    static_cast<uint8_t*>(image.data),
    static_cast<uint8_t*>(image.data) + size
  );
  UnloadImage(image);
  return result;
#endif
}

} // namespace ura
