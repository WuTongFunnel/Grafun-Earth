#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

// Rows run top to bottom. Earth is RGBA8, Milkway is linear RGBA16 UNORM
// and the Grafun optical tables are RGBA32F. Call after CoInitializeEx.
struct Pixels {
    uint32_t width, height;
    std::vector<uint8_t> bytes;
};

Pixels loadTexture(const std::filesystem::path& path);
Pixels loadCloudMap(const std::filesystem::path& path);
void savePNG(const std::filesystem::path& path, uint32_t width, uint32_t height, const uint8_t* rgba);
void saveHDR(const std::filesystem::path& path, uint32_t width, uint32_t height, const float* rgba);
