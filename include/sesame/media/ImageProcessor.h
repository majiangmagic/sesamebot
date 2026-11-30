#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sesame
{
    // 准备发给模型的一张图
    class PreparedImage
    {
    public:
        // 图片字节
        std::vector<std::uint8_t> data;

        // MIME 类型
        std::string mimeType;
    };

    // 图片处理结果：附带给模型的说明信息
    class PreparedResult
    {
    public:
        // 是否成功
        bool ok = false;

        // 失败原因
        std::string error;

        // 原始字节数
        std::size_t originalBytes = 0;

        // 是否是动图
        bool animated = false;

        // 原图总帧数
        int frameCount = 0;

        // 实际抽了几帧
        int sampledFrames = 0;

        // 准备好的一到多张图
        std::vector<PreparedImage> images;
    };

    // 看图前的图片处理：按类型分档，保证送进模型的东西可控。
    class ImageProcessor
    {
    public:
        // 从 http 链接下载或从本地路径读取，返回原始字节；失败返回空
        static std::vector<std::uint8_t> LoadBytes(const std::string& location);

        // 按档位处理图片：
        //   动图      → 抽帧拼 3×3，最多 6 张
        //   静图      → 有 Alpha 时先合成白底，再按原文件体积分流
        //   小静图    → 原样或将合成后的位图输出为 PNG
        //   大静图    → 长边不超过 1280，JPEG 88
        // 另外两道闸：空图拒收、超过 12 MB 拒收。
        static PreparedResult Prepare(const std::vector<std::uint8_t>& input);

        // 取一张图字节转 data URI，便于直接交给模型
        static std::string ToDataUri(const PreparedImage& image);
    };
}
