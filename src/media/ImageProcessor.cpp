#include "sesame/media/ImageProcessor.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>

#include "sesame/transport/platform/Sha1Base64.h"

namespace sesame
{
    namespace
    {
        // 超过这个体积直接拒收，再大就是浪费
        constexpr std::size_t kMaxInputBytes = 12 * 1024 * 1024;

        // 静图按原文件体积分档，小图保留原尺寸
        constexpr std::size_t kOriginalMaxBytes = 400 * 1024;

        // 静图缩放上限与质量
        constexpr unsigned int kStaticMaxEdge = 1280;
        constexpr unsigned long kStaticQuality = 88;

        // 动图抽帧：每格边长、每行格数、最多几张、目标帧间隔
        constexpr unsigned int kAnimCell = 240;
        constexpr int kAnimCols = 3;
        constexpr int kAnimPerSheet = kAnimCols * kAnimCols;
        constexpr int kAnimMaxSheets = 6;
        constexpr double kAnimIntervalSeconds = 0.5;
        constexpr unsigned int kAnimMaxEdge = 1024;
        constexpr unsigned long kAnimQuality = 85;

        // GDI+ 只在第一次用到时启动
        bool EnsureGdiplus()
        {
            static const bool ready = []() {
                Gdiplus::GdiplusStartupInput input;
                ULONG_PTR token = 0;
                return Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
            }();
            return ready;
        }

        // 按 MIME 类型找 GDI+ 编码器的 CLSID
        bool ResolveEncoder(const wchar_t* mimeType, CLSID* result)
        {
            UINT count = 0;
            UINT size = 0;
            if (Gdiplus::GetImageEncodersSize(&count, &size) != Gdiplus::Ok || size == 0)
            {
                return false;
            }

            std::vector<std::uint8_t> buffer(size);
            auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
            if (Gdiplus::GetImageEncoders(count, size, codecs) != Gdiplus::Ok)
            {
                return false;
            }

            for (UINT index = 0; index < count; ++index)
            {
                if (wcscmp(codecs[index].MimeType, mimeType) == 0)
                {
                    *result = codecs[index].Clsid;
                    return true;
                }
            }
            return false;
        }

        // 按文件头判断 MIME 类型，原样送的时候要用对标签
        std::string SniffMime(const std::vector<std::uint8_t>& data)
        {
            if (data.size() >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF)
            {
                return "image/jpeg";
            }
            if (data.size() >= 8 && data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E &&
                data[3] == 0x47)
            {
                return "image/png";
            }
            if (data.size() >= 6 && data[0] == 'G' && data[1] == 'I' && data[2] == 'F')
            {
                return "image/gif";
            }
            if (data.size() >= 12 && data[0] == 'R' && data[1] == 'I' && data[2] == 'F' &&
                data[3] == 'F' && data[8] == 'W' && data[9] == 'E' && data[10] == 'B' &&
                data[11] == 'P')
            {
                return "image/webp";
            }
            if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M')
            {
                return "image/bmp";
            }
            return "image/jpeg";
        }

        // 把位图编码成指定格式，失败返回空。
        std::vector<std::uint8_t> EncodeBitmap(Gdiplus::Bitmap* bitmap, const wchar_t* mimeType,
                                              const Gdiplus::EncoderParameters* parameters = nullptr)
        {
            CLSID encoder = {};
            if (!ResolveEncoder(mimeType, &encoder))
            {
                return {};
            }

            IStream* stream = SHCreateMemStream(nullptr, 0);
            if (stream == nullptr)
            {
                return {};
            }

            std::vector<std::uint8_t> result;
            if (bitmap->Save(stream, &encoder, parameters) == Gdiplus::Ok)
            {
                STATSTG statistics = {};
                if (stream->Stat(&statistics, STATFLAG_NONAME) == S_OK &&
                    statistics.cbSize.QuadPart > 0)
                {
                    const std::size_t total = static_cast<std::size_t>(statistics.cbSize.QuadPart);
                    std::vector<std::uint8_t> buffer(total);
                    LARGE_INTEGER origin = {};
                    stream->Seek(origin, STREAM_SEEK_SET, nullptr);
                    ULONG readBytes = 0;
                    if (stream->Read(buffer.data(), static_cast<ULONG>(total), &readBytes) == S_OK &&
                        readBytes > 0)
                    {
                        buffer.resize(readBytes);
                        result = std::move(buffer);
                    }
                }
            }

            stream->Release();
            return result;
        }

        std::vector<std::uint8_t> EncodeJpeg(Gdiplus::Bitmap* bitmap, unsigned long quality)
        {
            Gdiplus::EncoderParameters parameters = {};
            parameters.Count = 1;
            parameters.Parameter[0].Guid = Gdiplus::EncoderQuality;
            parameters.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
            parameters.Parameter[0].NumberOfValues = 1;
            parameters.Parameter[0].Value = &quality;
            return EncodeBitmap(bitmap, L"image/jpeg", &parameters);
        }

        // 等比缩放到最长边不超过 limit
        Gdiplus::Bitmap* ScaleTo(Gdiplus::Bitmap* source, unsigned int limit)
        {
            const UINT width = source->GetWidth();
            const UINT height = source->GetHeight();
            if (width == 0 || height == 0)
            {
                return nullptr;
            }

            const UINT longest = (width > height) ? width : height;
            UINT targetWidth = width;
            UINT targetHeight = height;
            if (longest > limit)
            {
                const double ratio = static_cast<double>(limit) / static_cast<double>(longest);
                targetWidth = std::max<UINT>(1, static_cast<UINT>(width * ratio));
                targetHeight = std::max<UINT>(1, static_cast<UINT>(height * ratio));
            }

            auto* scaled = new Gdiplus::Bitmap(targetWidth, targetHeight, PixelFormat24bppRGB);
            {
                Gdiplus::Graphics graphics(scaled);
                graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
                graphics.DrawImage(source, 0, 0, targetWidth, targetHeight);
            }
            return scaled;
        }

        // 判断是否带透明通道：RGBA / LA / 带 transparency 的调色板
        bool HasAlpha(Gdiplus::Bitmap* bitmap)
        {
            const Gdiplus::PixelFormat format = bitmap->GetPixelFormat();
            if (format == PixelFormat32bppARGB || format == PixelFormat32bppPARGB ||
                format == PixelFormat64bppARGB || format == PixelFormat64bppPARGB)
            {
                return true;
            }
            // 调色板图带透明色时也算
            if (format == PixelFormat8bppIndexed || format == PixelFormat4bppIndexed ||
                format == PixelFormat1bppIndexed)
            {
                UINT size = bitmap->GetPaletteSize();
                if (size > 0)
                {
                    std::vector<std::uint8_t> buffer(size);
                    auto* palette = reinterpret_cast<Gdiplus::ColorPalette*>(buffer.data());
                    if (bitmap->GetPalette(palette, size) == Gdiplus::Ok)
                    {
                        for (UINT index = 0; index < palette->Count; ++index)
                        {
                            if ((palette->Entries[index] >> 24) != 0xFF)
                            {
                                return true;
                            }
                        }
                    }
                }
            }
            return false;
        }

        // 铺白底：把透明像素压到白色背景上，避免转 JPEG 后变黑
        std::unique_ptr<Gdiplus::Bitmap> FlattenOnWhite(Gdiplus::Bitmap* source)
        {
            const UINT width = source->GetWidth();
            const UINT height = source->GetHeight();
            if (width == 0 || height == 0)
            {
                return nullptr;
            }

            auto canvas = std::make_unique<Gdiplus::Bitmap>(width, height, PixelFormat24bppRGB);
            Gdiplus::Graphics graphics(canvas.get());
            if (graphics.Clear(Gdiplus::Color(255, 255, 255, 255)) != Gdiplus::Ok ||
                graphics.DrawImage(source, 0, 0, width, height) != Gdiplus::Ok)
            {
                return nullptr;
            }
            return canvas;
        }

        // 把若干帧拼成 kAnimCols × kAnimCols 的网格，不足的格子留黑
        Gdiplus::Bitmap* RenderSheet(const std::vector<Gdiplus::Bitmap*>& frames)
        {
            if (frames.empty())
            {
                return nullptr;
            }

            UINT cellWidth = 0;
            UINT cellHeight = 0;
            for (Gdiplus::Bitmap* frame : frames)
            {
                cellWidth = std::max<UINT>(cellWidth, frame->GetWidth());
                cellHeight = std::max<UINT>(cellHeight, frame->GetHeight());
            }
            if (cellWidth == 0 || cellHeight == 0)
            {
                return nullptr;
            }

            auto* sheet = new Gdiplus::Bitmap(static_cast<INT>(cellWidth * kAnimCols),
                                             static_cast<INT>(cellHeight * kAnimCols),
                                             PixelFormat24bppRGB);
            {
                Gdiplus::Graphics graphics(sheet);
                graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                Gdiplus::SolidBrush black(Gdiplus::Color(255, 0, 0, 0));
                graphics.FillRectangle(&black, 0, 0,
                                       static_cast<INT>(cellWidth * kAnimCols),
                                       static_cast<INT>(cellHeight * kAnimCols));

                for (std::size_t index = 0; index < frames.size(); ++index)
                {
                    Gdiplus::Bitmap* frame = frames[index];
                    const INT x = static_cast<INT>((index % kAnimCols) * cellWidth +
                                                   (cellWidth - frame->GetWidth()) / 2);
                    const INT y = static_cast<INT>((index / kAnimCols) * cellHeight +
                                                   (cellHeight - frame->GetHeight()) / 2);
                    graphics.DrawImage(frame, x, y, frame->GetWidth(), frame->GetHeight());
                }
            }
            return sheet;
        }
    }

    std::vector<std::uint8_t> ImageProcessor::LoadBytes(const std::string& location)
    {
        if (location.empty())
        {
            return {};
        }

        std::string path = location;
        const std::string prefix = "file:///";
        if (path.rfind(prefix, 0) == 0)
        {
            path = path.substr(prefix.size());
        }
        else if (path.rfind("file://", 0) == 0)
        {
            path = path.substr(7);
        }
        else if (path.rfind("http", 0) == 0)
        {
            // 网络地址由调用方用 HTTP 客户端下载
            return {};
        }

        std::replace(path.begin(), path.end(), '/', '\\');

        std::ifstream stream(std::filesystem::u8path(path), std::ios::binary);
        if (!stream.is_open())
        {
            return {};
        }

        std::ostringstream buffer;
        buffer << stream.rdbuf();
        const std::string content = buffer.str();
        return std::vector<std::uint8_t>(content.begin(), content.end());
    }

    PreparedResult ImageProcessor::Prepare(const std::vector<std::uint8_t>& input)
    {
        PreparedResult result;

        // 第一道闸：空图
        if (input.empty())
        {
            result.error = "图片是空的";
            return result;
        }

        // 第二道闸：超过 12 MB 不看了
        result.originalBytes = input.size();
        if (input.size() > kMaxInputBytes)
        {
            result.error = "图片太大，不看了";
            return result;
        }

        if (!EnsureGdiplus())
        {
            result.error = "图像解码器不可用";
            return result;
        }

        IStream* stream = SHCreateMemStream(input.data(), static_cast<UINT>(input.size()));
        if (stream == nullptr)
        {
            result.error = "图片解码失败";
            return result;
        }

        Gdiplus::Bitmap* source = Gdiplus::Bitmap::FromStream(stream);
        if (source == nullptr || source->GetLastStatus() != Gdiplus::Ok)
        {
            stream->Release();
            delete source;
            result.error = "图片解码失败";
            return result;
        }

        const UINT frameCount = source->GetFrameCount(&Gdiplus::FrameDimensionTime);
        const bool animated = frameCount > 1;

        // ① 动图：抽帧拼网格
        if (animated)
        {
            result.frameCount = static_cast<int>(frameCount);

            const int wanted = static_cast<int>(frameCount);
            const int ceiling = kAnimPerSheet * kAnimMaxSheets;
            const int sampled = std::max(kAnimPerSheet, std::min(ceiling, wanted));
            result.sampledFrames = sampled;

            std::vector<Gdiplus::Bitmap*> thumbs;
            thumbs.reserve(static_cast<std::size_t>(sampled));

            for (int step = 0; step < sampled; ++step)
            {
                // 均匀取样，保证覆盖整段动画
                const UINT frameIndex = static_cast<UINT>(
                    (static_cast<double>(step) / sampled) * frameCount);
                if (source->SelectActiveFrame(&Gdiplus::FrameDimensionTime, frameIndex) !=
                    Gdiplus::Ok)
                {
                    break;
                }

                Gdiplus::Bitmap* scaled = ScaleTo(source, kAnimCell);
                if (scaled != nullptr)
                {
                    thumbs.push_back(scaled);
                }
            }

            for (std::size_t start = 0; start < thumbs.size();
                 start += static_cast<std::size_t>(kAnimPerSheet))
            {
                std::vector<Gdiplus::Bitmap*> slice;
                for (std::size_t index = start;
                     index < thumbs.size() &&
                     index < start + static_cast<std::size_t>(kAnimPerSheet);
                     ++index)
                {
                    slice.push_back(thumbs[index]);
                }

                Gdiplus::Bitmap* sheet = RenderSheet(slice);
                if (sheet != nullptr)
                {
                    Gdiplus::Bitmap* limited = ScaleTo(sheet, kAnimMaxEdge);
                    Gdiplus::Bitmap* target = (limited != nullptr) ? limited : sheet;
                    const std::vector<std::uint8_t> encoded =
                        EncodeJpeg(target, kAnimQuality);
                    if (!encoded.empty())
                    {
                        PreparedImage image;
                        image.data = encoded;
                        image.mimeType = "image/jpeg";
                        result.images.push_back(std::move(image));
                    }
                    if (limited != nullptr)
                    {
                        delete limited;
                    }
                    delete sheet;
                }
            }

            for (Gdiplus::Bitmap* thumb : thumbs)
            {
                delete thumb;
            }

            source->SelectActiveFrame(&Gdiplus::FrameDimensionTime, 0);
            delete source;
            stream->Release();

            result.ok = !result.images.empty();
            if (!result.ok)
            {
                result.error = "动图抽帧失败";
            }
            return result;
        }

        // 有 Alpha 时只合成白底位图，编码留到最终输出。
        const bool alpha = HasAlpha(source);
        auto flattened = alpha ? FlattenOnWhite(source) : nullptr;
        if (alpha && !flattened)
        {
            delete source;
            stream->Release();
            result.error = "图片铺白底失败";
            return result;
        }

        PreparedImage image;
        Gdiplus::Bitmap* bitmap = flattened ? flattened.get() : source;
        if (input.size() <= kOriginalMaxBytes)
        {
            // 已合成的位图需要生成新字节，保持原尺寸并无损输出。
            image.data = flattened ? EncodeBitmap(bitmap, L"image/png") : input;
            image.mimeType = flattened ? "image/png" : SniffMime(input);
        }
        else
        {
            std::unique_ptr<Gdiplus::Bitmap> scaled(ScaleTo(bitmap, kStaticMaxEdge));
            image.data = EncodeJpeg(scaled ? scaled.get() : bitmap, kStaticQuality);
            image.mimeType = "image/jpeg";
        }
        delete source;
        stream->Release();

        if (image.data.empty())
        {
            result.error = "图片编码失败";
            return result;
        }

        result.images.push_back(std::move(image));
        result.ok = true;
        return result;
    }

    std::string ImageProcessor::ToDataUri(const PreparedImage& image)
    {
        if (image.data.empty())
        {
            return std::string();
        }
        return "data:" + image.mimeType + ";base64," + Base64Codec::Encode(image.data);
    }
}
