#include "image.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

namespace {
using Microsoft::WRL::ComPtr;
using std::filesystem::path;

void check(HRESULT status, const path& file) {
    if (FAILED(status))
        throw std::runtime_error("WIC error " + std::to_string(status) + " on " + file.u8string());
}

ComPtr<IWICImagingFactory> imagingFactory(const path& file) {
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(&factory)), file);
    return factory;
}

size_t pixelCount(uint32_t w, uint32_t h) {
    // IWICBitmapSource::CopyPixels takes a UINT byte count.
    if (!w || !h || uint64_t(w) * h > UINT32_MAX / 4)
        throw std::runtime_error("Invalid image dimensions");
    return size_t(w) * h;
}

Pixels loadTable(const path& file) {
    struct Table {
        const wchar_t* name;
        uint32_t width, height, channels;
    };
    static constexpr Table tables[] = {
        {L"transmittance.bin", 1024, 1024, 4},
        {L"ozone.bin", 1024, 1024, 3},
        {L"multiscattering.bin", 1024, 512, 3},
        {L"sky_irradiance.bin", 1024, 1024, 3},
        {L"night_scattering.bin", 256, 256, 3}
    };
    const auto name = file.filename();
    const auto it = std::find_if(std::begin(tables), std::end(tables),
        [&](const Table& t) { return _wcsicmp(name.c_str(), t.name) == 0; });
    if (it == std::end(tables)) throw std::runtime_error("Unknown LUT: " + file.u8string());

    const size_t count = size_t(it->width) * it->height;
    const std::streamsize bytes = count * it->channels * sizeof(float);
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (input.tellg() != bytes)
        throw std::runtime_error("Missing LUT or unexpected length: " + file.u8string());
    Pixels pixels{it->width, it->height, std::vector<uint8_t>(count * 4 * sizeof(float))};
    auto* data = pixels.bytes.data();
    if (!input.seekg(0).read(reinterpret_cast<char*>(data), bytes))
        throw std::runtime_error("Could not read LUT: " + file.u8string());
    if (it->channels == 3) {
        // Expand backwards to avoid a second allocation. RGB remains bit exact.
        constexpr float alpha = 1.0f;
        for (size_t i = count; i-- > 0;) {
            std::memmove(data + 16 * i, data + 12 * i, 12);
            std::memcpy(data + 16 * i + 12, &alpha, 4);
        }
    }
    return pixels;
}

void decodeMilkway(uint8_t* data, size_t count) {
    // Match gfDecodeMilkyWayLog8 before linear filtering and mip generation.
    std::array<uint16_t, 256> table;
    for (size_t i = 0; i < table.size(); ++i)
        table[i] = uint16_t(std::lround((std::exp2(14.0 * i / 255.0) - 1.0) * 65535.0 / 16383.0));
    for (size_t i = count; i-- > 0;) {
        const uint8_t* src = data + 4 * i;
        const uint16_t rgba[] = {table[src[0]], table[src[1]], table[src[2]], 65535};
        std::memcpy(data + 8 * i, rgba, sizeof(rgba));
    }
}

std::array<uint8_t, 4> toRGBE(const float* rgba) {
    float rgb[3];
    for (int c = 0; c < 3; ++c)
        rgb[c] = std::isfinite(rgba[c]) ? std::max(rgba[c], 0.0f) : 0.0f;
    const float peak = std::max({rgb[0], rgb[1], rgb[2]});
    if (peak < 1e-32f) return {};
    int e;
    std::frexp(peak, &e);
    e = std::min(e, 127);
    const double scale = std::ldexp(256.0, -e);
    const auto quantize = [scale](float v) { return uint8_t(std::min(255.0, v * scale)); };
    return {quantize(rgb[0]), quantize(rgb[1]), quantize(rgb[2]), uint8_t(e + 128)};
}

// Radiance encodes each channel separately. A packet holds 1..128 literals
// or a run of at most 127 equal values, with 128 added to the repeat count.
void writeChannel(std::ostream& out, const uint8_t* data, size_t n) {
    size_t start = 0;
    auto literals = [&](size_t end) {
        if (end == start) return;
        out.put(char(end - start));
        out.write(reinterpret_cast<const char*>(data + start), end - start);
        start = end;
    };
    for (size_t i = 0; i < n;) {
        size_t run = 1;
        while (run < 127 && i + run < n && data[i + run] == data[i]) ++run;
        if (run >= 4) {
            literals(i);
            out.put(char(128 + run));
            out.put(char(data[i]));
            i += run;
            start = i;
        } else {
            ++i;
            if (i - start == 128) literals(i);
        }
    }
    literals(n);
}
} // namespace

Pixels loadTexture(const std::filesystem::path& file) {
    if (_wcsicmp(file.extension().c_str(), L".bin") == 0) return loadTable(file);
    const bool stars = _wcsicmp(file.filename().c_str(), L"Milkway.png") == 0;
    auto factory = imagingFactory(file);
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> source;
    check(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, &decoder), file);
    check(decoder->GetFrame(0, &frame), file);
    check(factory->CreateFormatConverter(&source), file);
    // Format conversion only. No profile transform, gamma transfer or premultiplication.
    check(source->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                             nullptr, 0.0, WICBitmapPaletteTypeCustom), file);
    Pixels result{};
    check(source->GetSize(&result.width, &result.height), file);
    const size_t n = pixelCount(result.width, result.height);
    result.bytes.resize(n * (stars ? 8 : 4));
    check(source->CopyPixels(nullptr, result.width * 4, UINT(n * 4), result.bytes.data()), file);
    if (stars) decodeMilkway(result.bytes.data(), n);
    return result;
}

Pixels loadCloudMap(const std::filesystem::path& file) {
    auto factory=imagingFactory(file);ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;ComPtr<IWICFormatConverter> gray;
    check(factory->CreateDecoderFromFilename(file.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder),file);
    check(decoder->GetFrame(0,&frame),file);Pixels result{};check(frame->GetSize(&result.width,&result.height),file);
    if(result.width!=8192||result.height!=4096)throw std::runtime_error("Cloud map is not 8192x4096");
    check(factory->CreateFormatConverter(&gray),file);
    check(gray->Initialize(frame.Get(),GUID_WICPixelFormat8bppGray,WICBitmapDitherTypeNone,nullptr,0.0,WICBitmapPaletteTypeCustom),file);
    result.bytes.resize(size_t(result.width)*result.height);
    check(gray->CopyPixels(nullptr,result.width,UINT(result.bytes.size()),result.bytes.data()),file);
    return result;
}
void savePNG(const std::filesystem::path& file, uint32_t w, uint32_t h, const uint8_t* rgba) {
    pixelCount(w, h);
    if (!rgba) throw std::runtime_error("Missing PNG pixels");
    auto factory = imagingFactory(file);
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    check(factory->CreateStream(&stream), file);
    check(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE), file);
    check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), file);
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), file);
    check(encoder->CreateNewFrame(&frame, nullptr), file);
    check(frame->Initialize(nullptr), file);
    check(frame->SetSize(w, h), file);
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    check(frame->SetPixelFormat(&format), file);
    if (format != GUID_WICPixelFormat32bppBGRA) throw std::runtime_error("Unsupported PNG format");
    ComPtr<IWICMetadataQueryWriter> metadata;
    check(frame->GetMetadataQueryWriter(&metadata), file);
    PROPVARIANT intent{};
    intent.vt = VT_UI1;
    intent.bVal = 0;  // sRGB, perceptual rendering intent
    check(metadata->SetMetadataByName(L"/sRGB/RenderingIntent", &intent), file);

    std::vector<uint8_t> row(w * 4);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t i = 0; i < w * 4; i += 4) {
            row[i] = rgba[i + 2];
            row[i + 1] = rgba[i + 1];
            row[i + 2] = rgba[i];
            row[i + 3] = rgba[i + 3];
        }
        check(frame->WritePixels(1, w * 4, w * 4, row.data()), file);
        rgba += w * 4;
    }
    check(frame->Commit(), file);
    check(encoder->Commit(), file);
}

void saveHDR(const std::filesystem::path& file, uint32_t w, uint32_t h, const float* rgba) {
    pixelCount(w, h);
    if (!rgba) throw std::runtime_error("Missing HDR pixels");
    std::ofstream out(file, std::ios::binary);
    if (!out) throw std::runtime_error("Could not open HDR: " + file.u8string());
    out << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " << h << " +X " << w << '\n';
    const bool rle = w >= 8 && w <= 32767;
    std::vector<uint8_t> row(w * 4);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x, rgba += 4) {
            const auto pixel = toRGBE(rgba);
            for (uint32_t c = 0; c < 4; ++c)
                row[rle ? c * w + x : x * 4 + c] = pixel[c];
        }
        if (rle) {
            const char header[] = {2, 2, char(w >> 8), char(w & 255)};
            out.write(header, 4);
            for (uint32_t c = 0; c < 4; ++c) writeChannel(out, row.data() + c * w, w);
        } else {
            out.write(reinterpret_cast<const char*>(row.data()), row.size());
        }
    }
    out.close();
    if (!out) throw std::runtime_error("Could not write HDR: " + file.u8string());
}
