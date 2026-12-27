// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The plain image and its three error metrics. See `image.h`.

#include "image.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace sculper::render {

namespace {

int clamped_index(int index, int size) {
  if (index < 0) return 0;
  if (index >= size) return size - 1;
  return index;
}

}  // namespace

const float* Image::clamped(int x, int y) const {
  return at(clamped_index(x, width), clamped_index(y, height));
}

float* Image::add_pixel(float red, float green, float blue) {
  rgb.push_back(red);
  rgb.push_back(green);
  rgb.push_back(blue);
  return rgb.data() ? rgb.data() + rgb.size() - 3 : nullptr;
}

Image make_image(int width, int height, float red, float green, float blue) {
  Image image;
  if (width <= 0 || height <= 0) return image;
  image.width = width;
  image.height = height;
  image.rgb.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3, 0.0f);
  for (std::size_t index = 0; index < image.pixels(); ++index) {
    image.rgb[index * 3 + 0] = red;
    image.rgb[index * 3 + 1] = green;
    image.rgb[index * 3 + 2] = blue;
  }
  return image;
}

double rmse(const Image& left, const Image& right) {
  if (!left.valid() || !right.valid() || left.width != right.width || left.height != right.height) {
    return -1.0;
  }
  double total = 0.0;
  for (std::size_t index = 0; index < left.rgb.size(); ++index) {
    const double difference = static_cast<double>(left.rgb[index]) - static_cast<double>(right.rgb[index]);
    total += difference * difference;
  }
  return std::sqrt(total / static_cast<double>(left.rgb.size()));
}

double mean_absolute_error(const Image& left, const Image& right) {
  if (!left.valid() || !right.valid() || left.width != right.width || left.height != right.height) {
    return -1.0;
  }
  double total = 0.0;
  for (std::size_t index = 0; index < left.rgb.size(); ++index) {
    total += std::fabs(static_cast<double>(left.rgb[index]) - static_cast<double>(right.rgb[index]));
  }
  return total / static_cast<double>(left.rgb.size());
}

double max_absolute_error(const Image& left, const Image& right) {
  if (!left.valid() || !right.valid() || left.width != right.width || left.height != right.height) {
    return -1.0;
  }
  double worst = 0.0;
  for (std::size_t index = 0; index < left.rgb.size(); ++index) {
    worst = std::max(worst, std::fabs(static_cast<double>(left.rgb[index]) - static_cast<double>(right.rgb[index])));
  }
  return worst;
}

}  // namespace sculper::render
