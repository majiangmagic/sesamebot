#include "Preview.h"

#include <algorithm>
#include <memory>

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <wrl/client.h>

namespace
{
    using Microsoft::WRL::ComPtr;

    class ImagingContext
    {
    public:
        ImagingContext()
        {
            const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            m_uninitialize = SUCCEEDED(initialized);
            if (m_uninitialize || initialized == RPC_E_CHANGED_MODE)
            {
                CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(factory.GetAddressOf()));
            }
            Gdiplus::GdiplusStartupInput input;
            if (Gdiplus::GdiplusStartup(&m_token, &input, nullptr) != Gdiplus::Ok)
            {
                m_token = 0;
            }
        }

        ~ImagingContext()
        {
            factory.Reset();
            if (m_token) Gdiplus::GdiplusShutdown(m_token);
            if (m_uninitialize) CoUninitialize();
        }

        bool Ready() const { return factory && m_token; }

        ComPtr<IWICImagingFactory> factory;

    private:
        ULONG_PTR m_token = 0;
        bool m_uninitialize = false;
    };

    std::unique_ptr<Gdiplus::Bitmap> ReadFrame(IWICImagingFactory* factory,
                                              const std::filesystem::path& path, UINT maxEdge)
    {
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT width = 0, height = 0;
        if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                       WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) ||
            FAILED(decoder->GetFrame(0, frame.GetAddressOf())) ||
            FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0)
        {
            return nullptr;
        }

        const auto scale = std::min(1.0, static_cast<double>(maxEdge) / std::max(width, height));
        const auto scaledWidth = std::max(1U, static_cast<UINT>(width * scale));
        const auto scaledHeight = std::max(1U, static_cast<UINT>(height * scale));
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateBitmapScaler(scaler.GetAddressOf())) ||
            FAILED(scaler->Initialize(frame.Get(), scaledWidth, scaledHeight,
                                      WICBitmapInterpolationModeFant)) ||
            FAILED(factory->CreateFormatConverter(converter.GetAddressOf())) ||
            FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA,
                    WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        {
            return nullptr;
        }

        auto bitmap = std::make_unique<Gdiplus::Bitmap>(
            static_cast<INT>(scaledWidth), static_cast<INT>(scaledHeight), PixelFormat32bppPARGB);
        Gdiplus::Rect rect(0, 0, static_cast<INT>(scaledWidth), static_cast<INT>(scaledHeight));
        Gdiplus::BitmapData bits{};
        if (bitmap->LockBits(&rect, Gdiplus::ImageLockModeWrite, PixelFormat32bppPARGB, &bits)
            != Gdiplus::Ok)
        {
            return nullptr;
        }
        const auto stride = static_cast<UINT>(bits.Stride);
        const HRESULT copied = converter->CopyPixels(nullptr, stride, stride * scaledHeight,
                                                     static_cast<BYTE*>(bits.Scan0));
        bitmap->UnlockBits(&bits);
        return SUCCEEDED(copied) ? std::move(bitmap) : nullptr;
    }

    std::string Jpeg(Gdiplus::Bitmap& image, ULONG quality)
    {
        // Windows GDI+ 内置的 JPEG 编码器。
        const CLSID encoder = {0x557cf401, 0x1a04, 0x11d3,
                               {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        ComPtr<IStream> stream;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf()))) return {};
        Gdiplus::EncoderParameters params{};
        params.Count = 1;
        params.Parameter[0].Guid = Gdiplus::EncoderQuality;
        params.Parameter[0].NumberOfValues = 1;
        params.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
        params.Parameter[0].Value = &quality;
        if (image.Save(stream.Get(), &encoder, &params) != Gdiplus::Ok) return {};

        STATSTG stats{};
        HGLOBAL storage = nullptr;
        if (FAILED(stream->Stat(&stats, STATFLAG_NONAME)) ||
            FAILED(GetHGlobalFromStream(stream.Get(), &storage))) return {};
        const auto* data = static_cast<const char*>(GlobalLock(storage));
        if (!data) return {};
        const std::string bytes(data, static_cast<std::size_t>(stats.cbSize.QuadPart));
        GlobalUnlock(storage);
        return bytes;
    }
}

namespace meme
{
    std::string Base64(const std::string& bytes)
    {
        if (bytes.empty()) return {};
        DWORD size = 0;
        constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
        const auto count = static_cast<DWORD>(bytes.size());
        const auto* data = reinterpret_cast<const BYTE*>(bytes.data());
        if (!CryptBinaryToStringA(data, count, flags, nullptr, &size)) return {};
        std::string encoded(size, '\0');
        if (!CryptBinaryToStringA(data, count, flags, encoded.data(), &size)) return {};
        encoded.resize(size);
        return encoded;
    }

    std::string Thumbnail(const std::filesystem::path& path)
    {
        ImagingContext imaging;
        if (!imaging.Ready()) return {};
        auto frame = ReadFrame(imaging.factory.Get(), path, 260);
        return frame ? Jpeg(*frame, 72) : "";
    }

    std::string ContactSheet(const std::vector<std::pair<int, std::filesystem::path>>& tiles)
    {
        ImagingContext imaging;
        if (!imaging.Ready()) return {};

        constexpr INT cell = 300, labelHeight = 26;
        std::vector<std::pair<int, std::unique_ptr<Gdiplus::Bitmap>>> frames;
        for (const auto& [number, path] : tiles)
        {
            auto frame = ReadFrame(imaging.factory.Get(), path, cell);
            if (frame) frames.emplace_back(number, std::move(frame));
        }
        if (frames.empty()) return {};
        const INT count = static_cast<INT>(frames.size());
        const INT columns = std::min(3, count);
        const INT rows = (count + columns - 1) / columns;
        Gdiplus::Bitmap sheet(columns * cell, rows * (cell + labelHeight), PixelFormat24bppRGB);
        {
            Gdiplus::Graphics graphics(&sheet);
            graphics.Clear(Gdiplus::Color(26, 26, 28));
            Gdiplus::SolidBrush label(Gdiplus::Color(245, 245, 245));
            Gdiplus::SolidBrush ink(Gdiplus::Color(0, 0, 0));
            Gdiplus::Font font(L"Arial", 18, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

            for (INT i = 0; i < count; ++i)
            {
                const INT x = i % columns * cell;
                const INT y = i / columns * (cell + labelHeight);
                const auto& [number, frame] = frames[i];
                const auto width = static_cast<INT>(frame->GetWidth());
                const auto height = static_cast<INT>(frame->GetHeight());
                graphics.DrawImage(frame.get(), x + (cell - width) / 2,
                                   y + (cell - height) / 2, width, height);
                graphics.FillRectangle(&label, x, y + cell, cell, labelHeight);
                const auto text = L"#" + std::to_wstring(number);
                graphics.DrawString(text.c_str(), -1, &font,
                    Gdiplus::PointF(static_cast<float>(x + 6), static_cast<float>(y + cell + 3)),
                    &ink);
            }
        }
        return Jpeg(sheet, 80);
    }
}
