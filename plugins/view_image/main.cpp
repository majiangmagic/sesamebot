// SesameBot 插件：view_image —— 按 URL 看图。
//
// 流程（严格按设计走，全部在本机完成）：
//   1. 输入就是图片链接，下载下来
//   2. 判格式
//   3. 动图：按播放顺序抽帧，短动图也尽量填满一张 3×3，最多 6 张
//   4. 静图：先判透明，透明就加白底，不透明直接下一步；再判尺寸是否超阈值，超了缩小，没超放行
//   5. 交给 llm 看
//
// 依赖：公开头文件 + nlohmann/json + 系统 GDI+，不链接宿主库。

#include <algorithm>
#include <cstdint>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>

#include "sesame/plugin/PluginAbi.h"
#include "sesame/tools/ITool.h"

namespace
{
    // ── 参数 ────────────────────────────────────────────────────────────

    // 动图抽帧间隔（1/100 秒，和 GIF 帧时长同单位）
    constexpr int kFrameInterval = 50;

    // 拼图宫格：3×3，最多 6 张
    constexpr int kGridCols = 3;
    constexpr int kGridRows = 3;
    constexpr int kPerSheet = kGridCols * kGridRows;
    constexpr int kMaxSheets = 6;

    // 拼图单格长边
    constexpr unsigned int kCellEdge = 240;

    // 静图尺寸阈值：长边超过就缩小
    constexpr unsigned int kStaticMaxEdge = 1568;

    // 编码质量
    constexpr unsigned long kStaticQuality = 88;
    constexpr unsigned long kSheetQuality = 85;

    // GIF 帧时长属性（PropertyTagFrameDelay），单位 1/100 秒
    const PROPID kFrameDelayTag = 0x00005100;

    // 图床按 UA 防盗链，默认 UA 会被拦
    const char* kImageHeaders =
        "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
        "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36\r\n"
        "Accept: image/avif,image/webp,image/apng,image/*,*/*;q=0.8\r\n";

    // ── 基础设施 ────────────────────────────────────────────────────────

    // GDI+ 的 Bitmap 直接用 unique_ptr 管
    using BitmapPtr = std::unique_ptr<Gdiplus::Bitmap>;

    // 内存流 RAII：Bitmap 存活期间流不能释放
    struct StreamGuard
    {
        IStream* stream = nullptr;
        ~StreamGuard()
        {
            if (stream != nullptr)
            {
                stream->Release();
            }
        }
    };

    // GDI+ 进程内只启动一次
    bool EnsureGdiplus()
    {
        static const bool ready = []() {
            Gdiplus::GdiplusStartupInput input;
            ULONG_PTR token = 0;
            return Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
        }();
        return ready;
    }

    // 按文件头判格式
    enum class Kind
    {
        Jpeg,
        Png,
        Gif,
        Webp,
        Bmp,
        Unknown
    };

    Kind SniffKind(const std::vector<std::uint8_t>& data)
    {
        if (data.size() >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF)
        {
            return Kind::Jpeg;
        }
        if (data.size() >= 8 && data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E &&
            data[3] == 0x47)
        {
            return Kind::Png;
        }
        if (data.size() >= 3 && data[0] == 'G' && data[1] == 'I' && data[2] == 'F')
        {
            return Kind::Gif;
        }
        if (data.size() >= 12 && data[0] == 'R' && data[1] == 'I' && data[2] == 'F' &&
            data[3] == 'F' && data[8] == 'W' && data[9] == 'E' && data[10] == 'B' &&
            data[11] == 'P')
        {
            return Kind::Webp;
        }
        if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M')
        {
            return Kind::Bmp;
        }
        return Kind::Unknown;
    }

    std::string KindLabel(Kind kind)
    {
        switch (kind)
        {
        case Kind::Jpeg:
            return "JPEG";
        case Kind::Png:
            return "PNG";
        case Kind::Gif:
            return "GIF";
        case Kind::Webp:
            return "WEBP";
        case Kind::Bmp:
            return "BMP";
        default:
            return "未知格式";
        }
    }

    // 原样放行时用的 MIME
    std::string KindMime(Kind kind)
    {
        switch (kind)
        {
        case Kind::Jpeg:
            return "image/jpeg";
        case Kind::Png:
            return "image/png";
        case Kind::Gif:
            return "image/gif";
        case Kind::Webp:
            return "image/webp";
        case Kind::Bmp:
            return "image/bmp";
        default:
            return "application/octet-stream";
        }
    }

    // 按 MIME 找 GDI+ 编码器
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

    // 位图编码，失败返回空
    std::vector<std::uint8_t> EncodeBitmap(Gdiplus::Bitmap* bitmap, const wchar_t* mimeType,
                                           const unsigned long* quality)
    {
        if (bitmap == nullptr)
        {
            return {};
        }

        CLSID encoder = {};
        if (!ResolveEncoder(mimeType, &encoder))
        {
            return {};
        }

        Gdiplus::EncoderParameters parameters = {};
        if (quality != nullptr)
        {
            parameters.Count = 1;
            parameters.Parameter[0].Guid = Gdiplus::EncoderQuality;
            parameters.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
            parameters.Parameter[0].NumberOfValues = 1;
            parameters.Parameter[0].Value = const_cast<unsigned long*>(quality);
        }

        IStream* stream = SHCreateMemStream(nullptr, 0);
        if (stream == nullptr)
        {
            return {};
        }

        std::vector<std::uint8_t> result;
        if (bitmap->Save(stream, &encoder, quality != nullptr ? &parameters : nullptr) ==
            Gdiplus::Ok)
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

    // 等比缩放到最长边不超过 limit；fillWhite 为真时先铺白
    BitmapPtr ScaleTo(Gdiplus::Bitmap* source, unsigned int limit, bool fillWhite)
    {
        if (source == nullptr)
        {
            return nullptr;
        }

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

        BitmapPtr scaled(new Gdiplus::Bitmap(targetWidth, targetHeight, PixelFormat24bppRGB));
        if (scaled->GetLastStatus() != Gdiplus::Ok)
        {
            return nullptr;
        }

        Gdiplus::Graphics graphics(scaled.get());
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        if (fillWhite)
        {
            graphics.Clear(Gdiplus::Color(255, 255, 255, 255));
        }
        graphics.DrawImage(source, 0, 0, targetWidth, targetHeight);
        return scaled;
    }

    // 判透明：ARGB 像素格式，或调色板里有非全不透明项
    bool HasAlpha(Gdiplus::Bitmap* bitmap)
    {
        if (bitmap == nullptr)
        {
            return false;
        }

        const Gdiplus::PixelFormat format = bitmap->GetPixelFormat();
        if (format == PixelFormat32bppARGB || format == PixelFormat32bppPARGB ||
            format == PixelFormat64bppARGB || format == PixelFormat64bppPARGB)
        {
            return true;
        }

        if (format == PixelFormat8bppIndexed || format == PixelFormat4bppIndexed ||
            format == PixelFormat1bppIndexed)
        {
            const UINT size = bitmap->GetPaletteSize();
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

    // 透明就加白底：透明像素压到白背景上
    BitmapPtr FlattenOnWhite(Gdiplus::Bitmap* source)
    {
        if (source == nullptr)
        {
            return nullptr;
        }

        const UINT width = source->GetWidth();
        const UINT height = source->GetHeight();
        if (width == 0 || height == 0)
        {
            return nullptr;
        }

        BitmapPtr canvas(new Gdiplus::Bitmap(width, height, PixelFormat24bppRGB));
        if (canvas->GetLastStatus() != Gdiplus::Ok)
        {
            return nullptr;
        }

        Gdiplus::Graphics graphics(canvas.get());
        if (graphics.Clear(Gdiplus::Color(255, 255, 255, 255)) != Gdiplus::Ok ||
            graphics.DrawImage(source, 0, 0, width, height) != Gdiplus::Ok)
        {
            return nullptr;
        }
        return canvas;
    }

    // 若干帧拼成 3×3，格子按最大帧尺寸统一，居中贴
    BitmapPtr RenderSheet(const std::vector<Gdiplus::Bitmap*>& frames)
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

        BitmapPtr sheet(new Gdiplus::Bitmap(static_cast<INT>(cellWidth * kGridCols),
                                            static_cast<INT>(cellHeight * kGridRows),
                                            PixelFormat24bppRGB));
        if (sheet->GetLastStatus() != Gdiplus::Ok)
        {
            return nullptr;
        }

        Gdiplus::Graphics graphics(sheet.get());
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        graphics.Clear(Gdiplus::Color(255, 255, 255, 255));

        for (std::size_t index = 0; index < frames.size(); ++index)
        {
            Gdiplus::Bitmap* frame = frames[index];
            const INT x = static_cast<INT>((index % kGridCols) * cellWidth +
                                           (cellWidth - frame->GetWidth()) / 2);
            const INT y = static_cast<INT>((index / kGridCols) * cellHeight +
                                           (cellHeight - frame->GetHeight()) / 2);
            graphics.DrawImage(frame, x, y, frame->GetWidth(), frame->GetHeight());
        }
        return sheet;
    }

    // ── base64（data URI 用） ───────────────────────────────────────────

    const char* kBase64Alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::string Base64Encode(const std::vector<std::uint8_t>& raw)
    {
        std::string out;
        out.reserve((raw.size() + 2) / 3 * 4);
        std::size_t index = 0;
        while (index + 2 < raw.size())
        {
            const std::uint32_t block = (static_cast<std::uint32_t>(raw[index]) << 16) |
                                        (static_cast<std::uint32_t>(raw[index + 1]) << 8) |
                                        static_cast<std::uint32_t>(raw[index + 2]);
            out.push_back(kBase64Alphabet[(block >> 18) & 0x3F]);
            out.push_back(kBase64Alphabet[(block >> 12) & 0x3F]);
            out.push_back(kBase64Alphabet[(block >> 6) & 0x3F]);
            out.push_back(kBase64Alphabet[block & 0x3F]);
            index += 3;
        }

        const std::size_t rest = raw.size() - index;
        if (rest == 1)
        {
            const std::uint32_t block = static_cast<std::uint32_t>(raw[index]) << 16;
            out.push_back(kBase64Alphabet[(block >> 18) & 0x3F]);
            out.push_back(kBase64Alphabet[(block >> 12) & 0x3F]);
            out.push_back('=');
            out.push_back('=');
        }
        else if (rest == 2)
        {
            const std::uint32_t block = (static_cast<std::uint32_t>(raw[index]) << 16) |
                                        (static_cast<std::uint32_t>(raw[index + 1]) << 8);
            out.push_back(kBase64Alphabet[(block >> 18) & 0x3F]);
            out.push_back(kBase64Alphabet[(block >> 12) & 0x3F]);
            out.push_back(kBase64Alphabet[(block >> 6) & 0x3F]);
            out.push_back('=');
        }
        return out;
    }

    std::string ToDataUri(const std::vector<std::uint8_t>& raw, const std::string& mime)
    {
        if (raw.empty())
        {
            return std::string();
        }
        return "data:" + mime + ";base64," + Base64Encode(raw);
    }

    // ── 处理 ───────────────────────────────────────────────────────────

    // 处理结果：说明文本 + 交给 llm 看的图
    struct Prepared
    {
        bool ok = false;
        std::string error;
        std::string report;
        std::vector<std::string> dataUris;
    };

    // 读动图每帧时长（1/100 秒），缺失按 0.1s
    std::vector<int> ReadFrameDelays(Gdiplus::Bitmap* source, UINT frameCount)
    {
        std::vector<int> delays(static_cast<std::size_t>(frameCount), 10);
        if (frameCount == 0)
        {
            return delays;
        }

        const UINT size = source->GetPropertyItemSize(kFrameDelayTag);
        if (size == 0)
        {
            return delays;
        }

        std::vector<std::uint8_t> holder(size);
        auto* item = reinterpret_cast<Gdiplus::PropertyItem*>(holder.data());
        if (source->GetPropertyItem(kFrameDelayTag, size, item) != Gdiplus::Ok ||
            item->value == nullptr || item->type != PropertyTagTypeLong)
        {
            return delays;
        }

        const std::size_t count = item->length / sizeof(LONG);
        const auto* values = static_cast<const LONG*>(item->value);
        for (UINT index = 0; index < frameCount && index < count; ++index)
        {
            if (values[index] > 0)
            {
                delays[index] = static_cast<int>(values[index]);
            }
        }
        return delays;
    }

    // 动图：按播放顺序抽帧 → 拼 3×3 → 最多 6 张
    void BuildAnimatedSheets(Gdiplus::Bitmap* source, UINT frameCount, Prepared& out)
    {
        const std::vector<int> delays = ReadFrameDelays(source, frameCount);

        // 时间轴：每帧的结束时刻
        std::vector<std::int64_t> ends(delays.size(), 0);
        std::int64_t total = 0;
        for (std::size_t index = 0; index < delays.size(); ++index)
        {
            total += std::max(1, delays[index]);
            ends[index] = total;
        }

        const int limit = kPerSheet * kMaxSheets;
        const UINT minimum = std::min(frameCount, static_cast<UINT>(kPerSheet));

        // 每 0.5s 取当时那一帧，同一个源帧只取一次。
        std::vector<UINT> picked;
        for (int sample = 0; sample < limit && sample * kFrameInterval < total; ++sample)
        {
            const int moment = sample * kFrameInterval;
            const UINT index = static_cast<UINT>(
                std::upper_bound(ends.begin(), ends.end(), moment) - ends.begin());
            if (picked.empty() || picked.back() != index)
            {
                picked.push_back(index);
            }
        }

        // 不足一张时按原始帧序号补足采样，覆盖首尾，避免短动图只剩首帧。
        if (picked.size() < minimum)
        {
            picked.clear();
            for (UINT sample = 0; sample < minimum; ++sample)
            {
                const auto index = static_cast<std::uint64_t>(sample) * (frameCount - 1) / (minimum - 1);
                picked.push_back(static_cast<UINT>(index));
            }
        }

        // 逐帧取图缩到格子尺寸
        std::vector<BitmapPtr> thumbs;
        thumbs.reserve(picked.size());
        for (const UINT index : picked)
        {
            if (source->SelectActiveFrame(&Gdiplus::FrameDimensionTime, index) != Gdiplus::Ok)
            {
                break;
            }
            BitmapPtr scaled = ScaleTo(source, kCellEdge, true);
            if (scaled != nullptr)
            {
                thumbs.push_back(std::move(scaled));
            }
        }
        source->SelectActiveFrame(&Gdiplus::FrameDimensionTime, 0);

        if (thumbs.empty())
        {
            out.error = "动图抽帧失败";
            return;
        }

        // 每 9 帧拼一张，最多 6 张
        int sheets = 0;
        unsigned long quality = kSheetQuality;
        for (std::size_t start = 0; start < thumbs.size() && sheets < kMaxSheets;
             start += static_cast<std::size_t>(kPerSheet))
        {
            std::vector<Gdiplus::Bitmap*> slice;
            for (std::size_t index = start;
                 index < thumbs.size() && index < start + static_cast<std::size_t>(kPerSheet);
                 ++index)
            {
                slice.push_back(thumbs[index].get());
            }

            BitmapPtr sheet = RenderSheet(slice);
            if (sheet == nullptr)
            {
                continue;
            }

            const std::vector<std::uint8_t> encoded =
                EncodeBitmap(sheet.get(), L"image/jpeg", &quality);
            if (encoded.empty())
            {
                continue;
            }

            out.dataUris.push_back(ToDataUri(encoded, "image/jpeg"));
            ++sheets;
        }

        if (out.dataUris.empty())
        {
            out.error = "动图拼图编码失败";
            return;
        }

        std::ostringstream report;
        report << "动图：" << frameCount << " 帧，约 " << (static_cast<double>(total) / 100.0)
               << " 秒\n";
        report << "按播放顺序取 " << thumbs.size() << " 帧 → " << sheets << " 张 3×3 拼图\n";
        report << "图已附上，直接看。";
        out.report = report.str();
        out.ok = true;
    }

    // 静图：透明 → 加白底；再判尺寸，超阈值缩小，没超放行
    void BuildStaticImage(Gdiplus::Bitmap* source, const std::vector<std::uint8_t>& raw,
                          Kind kind, Prepared& out)
    {
        const bool alpha = HasAlpha(source);
        BitmapPtr flattened;
        if (alpha)
        {
            flattened = FlattenOnWhite(source);
            if (flattened == nullptr)
            {
                out.error = "透明通道加白底失败";
                return;
            }
        }
        Gdiplus::Bitmap* work = (flattened != nullptr) ? flattened.get() : source;

        const unsigned int width = work->GetWidth();
        const unsigned int height = work->GetHeight();
        const unsigned int longest = (width > height) ? width : height;
        const bool tooLarge = longest > kStaticMaxEdge;

        // 不透明、尺寸没超：原样放行
        if (!alpha && !tooLarge)
        {
            const std::string dataUri = ToDataUri(raw, KindMime(kind));
            if (dataUri.empty())
            {
                out.error = "图片编码失败";
                return;
            }
            out.dataUris.push_back(dataUri);

            std::ostringstream report;
            report << "静图：" << KindLabel(kind) << " " << width << "×" << height
                   << "，不透明，未超 " << kStaticMaxEdge << "，原样放行\n";
            report << "图已附上，直接看。";
            out.report = report.str();
            out.ok = true;
            return;
        }

        // 加过白底或超阈值：超阈值才缩放
        BitmapPtr scaled = tooLarge ? ScaleTo(work, kStaticMaxEdge, false) : nullptr;
        Gdiplus::Bitmap* target = (scaled != nullptr) ? scaled.get() : work;

        unsigned long quality = kStaticQuality;
        const std::vector<std::uint8_t> encoded =
            EncodeBitmap(target, L"image/jpeg", &quality);
        if (encoded.empty())
        {
            out.error = "图片编码失败";
            return;
        }
        out.dataUris.push_back(ToDataUri(encoded, "image/jpeg"));

        std::ostringstream report;
        report << "静图：" << KindLabel(kind) << " " << width << "×" << height;
        if (alpha)
        {
            report << "，透明 → 已加白底";
        }
        if (tooLarge)
        {
            report << "，超 " << kStaticMaxEdge << " → 缩到 " << target->GetWidth() << "×"
                   << target->GetHeight();
        }
        else
        {
            report << "，未超 " << kStaticMaxEdge << "，原尺寸";
        }
        report << "\n图已附上，直接看。";
        out.report = report.str();
        out.ok = true;
    }

    // 字节进，处理结果出
    Prepared ProcessImage(const std::vector<std::uint8_t>& raw)
    {
        Prepared out;
        if (raw.empty())
        {
            out.error = "图片是空的";
            return out;
        }
        if (!EnsureGdiplus())
        {
            out.error = "图像解码器不可用（GDI+ 启动失败）";
            return out;
        }

        const Kind kind = SniffKind(raw);

        StreamGuard guard;
        guard.stream = SHCreateMemStream(raw.data(), static_cast<UINT>(raw.size()));
        if (guard.stream == nullptr)
        {
            out.error = "图片解码失败（内存流创建失败）";
            return out;
        }

        BitmapPtr source(Gdiplus::Bitmap::FromStream(guard.stream));
        if (source == nullptr || source->GetLastStatus() != Gdiplus::Ok)
        {
            out.error = kind == Kind::Webp ? "GDI+ 解不了 WEBP，先转成 GIF/PNG/JPEG"
                                           : "图片解码失败，确认链接直通图片而不是网页";
            return out;
        }

        // 判格式：读得出多帧就是动图
        const UINT frameCount = source->GetFrameCount(&Gdiplus::FrameDimensionTime);
        if (frameCount > 1)
        {
            BuildAnimatedSheets(source.get(), frameCount, out);
            return out;
        }

        BuildStaticImage(source.get(), raw, kind, out);
        return out;
    }

    // ── 工具 ───────────────────────────────────────────────────────────

    class ViewImageTool final : public sesame::ITool
    {
    public:
        ViewImageTool()
        {
            m_name = "view_image";
            m_description =
                "Look at an image by URL. The image is downloaded and prepared locally first, "
                "then attached so you can see it.\n"
                "Preparation: animated images are sampled in playback order and tiled into 3x3 "
                "sheets (at most 6 sheets). When 0.5s sampling yields fewer than 9 distinct frames, "
                "up to 9 original frames are sampled across the animation. "
                "Static images with an alpha channel are flattened "
                "onto white; images whose long edge exceeds 1568 px are scaled down, everything "
                "else is passed through untouched.\n"
                "Use it when someone posts an image link and the answer depends on what is "
                "actually in the picture.\n"
                "Args:\n"
                "    url(string): image link";
            m_parametersJson =
                R"json({"type":"object","properties":{"url":{"type":"string","description":"Image URL"}},"required":["url"]})json";
        }

        void Bind(sesame::IBotContext* context)
        {
            m_context = context;
        }

        const std::string& GetName() const override
        {
            return m_name;
        }

        const std::string& GetDescription() const override
        {
            return m_description;
        }

        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            std::string url;
            try
            {
                const nlohmann::json arguments =
                    nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
                url = arguments.value("url", std::string());
            }
            catch (...)
            {
                return sesame::ToolResult::Failure("invalid arguments json");
            }

            if (url.empty())
            {
                return sesame::ToolResult::Failure("url is required");
            }
            if (m_context == nullptr || m_context->GetHttpClient() == nullptr)
            {
                return sesame::ToolResult::Failure("宿主没有提供 HTTP 客户端");
            }

            // 下载
            const sesame::HttpResponse response =
                m_context->GetHttpClient()->GetBinary(url, kImageHeaders);
            if (!response.succeeded || response.body.empty())
            {
                return sesame::ToolResult::Failure(
                    "下载失败（status=" + std::to_string(response.statusCode) +
                    (response.failureReason.empty() ? "" : "，" + response.failureReason) + "）");
            }

            const std::vector<std::uint8_t> raw(response.body.begin(), response.body.end());
            const Prepared prepared = ProcessImage(raw);
            if (!prepared.ok || prepared.dataUris.empty())
            {
                return sesame::ToolResult::Failure(prepared.error.empty() ? "看图失败"
                                                                          : prepared.error);
            }

            sesame::ToolResult result = sesame::ToolResult::Success(prepared.report);
            for (const std::string& dataUri : prepared.dataUris)
            {
                result.AddImageUrl(dataUri);
            }
            return result;
        }

        // 纯本地处理，可并行
        bool IsParallelSafe() const override
        {
            return true;
        }

    private:
        // 宿主上下文
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 工具描述
        std::string m_description;

        // 参数 Schema
        std::string m_parametersJson;
    };

    // ── 插件 ───────────────────────────────────────────────────────────

    class ViewImagePlugin final : public sesame::IPlugin
    {
    public:
        ViewImagePlugin()
        {
            m_manifest.name = "view_image";
            m_manifest.version = "0.1.0";
            m_manifest.author = "sesamebot";
            m_manifest.description =
                "Look at an image by URL: animated frames tiled into 3x3 sheets, alpha flattened "
                "onto white, oversized images scaled down";
        }

        const sesame::PluginManifest& GetManifest() const override
        {
            return m_manifest;
        }

        void OnLoad(sesame::IBotContext& context) override
        {
            m_tool.Bind(&context);
            context.RegisterTool(&m_tool);

            if (sesame::ILogger* logger = context.GetLogger())
            {
                logger->Write(sesame::LogLevel::Info, "plugin",
                              m_manifest.name + " loaded, host api=" +
                                  std::to_string(context.GetHostApiVersion()));
            }
        }

        void OnUnload() override
        {
        }

    private:
        // 静态描述
        sesame::PluginManifest m_manifest;

        // 看图工具
        ViewImageTool m_tool;
    };
}

// 导出接口版本
SESAME_PLUGIN_EXPORT int SesamePluginApiVersion()
{
    return sesame::PLUGIN_API_VERSION;
}

// 导出静态描述
SESAME_PLUGIN_EXPORT const sesame::PluginManifest* SesamePluginManifest()
{
    static const sesame::PluginManifest manifest = []() {
        sesame::PluginManifest value;
        value.name = "view_image";
        value.version = "0.1.0";
        value.author = "sesamebot";
        value.description =
            "Look at an image by URL: animated frames tiled into 3x3 sheets, alpha flattened "
            "onto white, oversized images scaled down";
        return value;
    }();
    return &manifest;
}

// 创建插件实例
SESAME_PLUGIN_EXPORT sesame::IPlugin* SesamePluginCreate(sesame::IBotContext* context)
{
    (void)context;
    return new ViewImagePlugin();
}

// 销毁插件实例
SESAME_PLUGIN_EXPORT void SesamePluginDestroy(sesame::IPlugin* plugin)
{
    delete plugin;
}
