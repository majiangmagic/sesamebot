#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <locale>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wincrypt.h>

#include "sesame/config/ConfigFiles.h"
#include "sesame/config/ConfigManager.h"
#include "sesame/plugin/PluginAbi.h"

namespace
{
    namespace fs = std::filesystem;
    using nlohmann::json;

    constexpr int kLabelHeight = 22;
    const fs::path kWorkRoot = fs::path("data") / "watch_video";

    std::string Trim(const std::string& text)
    {
        const auto first = text.find_first_not_of(" \t\r\n");
        return first == std::string::npos ? "" :
            text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
    }

    std::string ReadFile(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    std::wstring QuoteArgument(const std::wstring& arg)
    {
        std::wstring quoted = L"\"";
        std::size_t backslashes = 0;
        for (wchar_t ch : arg)
        {
            if (ch == L'\\')
            {
                ++backslashes;
                continue;
            }
            quoted.append(ch == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
            quoted += ch;
            backslashes = 0;
        }
        quoted.append(2 * backslashes, L'\\');
        return quoted + L'"';
    }

    struct ProcessResult
    {
        enum class Status { Success, Failed, Missing, Timeout };
        Status status;
        std::string output;
    };

    ProcessResult Run(const fs::path& program, const std::vector<std::wstring>& args,
                      const fs::path& work, DWORD timeoutSeconds)
    {
        const auto outputPath = work / "process.log";
        SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE output = CreateFileW(outputPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                    &attributes, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (output == INVALID_HANDLE_VALUE)
        {
            return {ProcessResult::Status::Failed, {}};
        }
        HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &attributes, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (input == INVALID_HANDLE_VALUE)
        {
            CloseHandle(output);
            return {ProcessResult::Status::Failed, {}};
        }

        std::wstring command = QuoteArgument(program.wstring());
        for (const auto& arg : args)
        {
            command += L" " + QuoteArgument(arg);
        }
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = input;
        startup.hStdOutput = output;
        startup.hStdError = output;
        PROCESS_INFORMATION child{};
        const BOOL started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
                                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child);
        const DWORD startError = GetLastError();
        CloseHandle(input);
        CloseHandle(output);
        if (!started)
        {
            const bool missing = startError == ERROR_FILE_NOT_FOUND || startError == ERROR_PATH_NOT_FOUND;
            return {missing ? ProcessResult::Status::Missing : ProcessResult::Status::Failed, {}};
        }

        CloseHandle(child.hThread);
        const DWORD wait = WaitForSingleObject(child.hProcess, timeoutSeconds * 1000);
        DWORD exitCode = 1;
        if (wait == WAIT_OBJECT_0)
        {
            GetExitCodeProcess(child.hProcess, &exitCode);
        }
        else
        {
            TerminateProcess(child.hProcess, 1);
            WaitForSingleObject(child.hProcess, INFINITE);
        }
        CloseHandle(child.hProcess);
        return {wait == WAIT_TIMEOUT ? ProcessResult::Status::Timeout :
                exitCode == 0 ? ProcessResult::Status::Success : ProcessResult::Status::Failed,
                ReadFile(outputPath)};
    }

    struct Workspace
    {
        fs::path directory;
        bool keep = false;

        Workspace()
        {
            const auto root = fs::absolute(kWorkRoot);
            fs::create_directories(root);
            static std::atomic<unsigned int> sequence{0};
            do
            {
                directory = root / (std::to_wstring(GetCurrentProcessId()) + L"-" +
                    std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++sequence));
            } while (!fs::create_directory(directory));
        }
        ~Workspace()
        {
            std::error_code error;
            if (keep)
            {
                fs::remove(directory / "process.log", error);
            }
            else
            {
                fs::remove_all(directory, error);
            }
        }
    };

    struct Settings
    {
        fs::path ffmpeg = L"ffmpeg.exe";
        fs::path ffprobe = L"ffprobe.exe";
        int maxFrames = 45;
        int tokenBudget = 8000;
        std::set<std::string> masters;
        std::set<std::string> admins;

        static std::set<std::string> RoleIds(const std::string& value)
        {
            std::istringstream entries(value);
            std::set<std::string> ids;
            for (std::string entry; std::getline(entries, entry, ',');)
            {
                entry = Trim(entry);
                if (!entry.empty())
                {
                    ids.insert(entry);
                }
            }
            return ids;
        }

        void Load()
        {
            const auto config = sesame::LoadPluginConfig(
                "watch_video", "astrbot_plugin_sesame_watch_video_config.json");
            if (config.is_object())
            {
                if (const auto frames = config.find("max_frames");
                    frames != config.end() && frames->is_number_integer() && *frames > 0)
                {
                    maxFrames = frames->get<int>();
                }
                if (const auto budget = config.find("token_budget");
                    budget != config.end() && budget->is_number_integer() && *budget >= 0)
                {
                    tokenBudget = budget->get<int>();
                }
            }
            const auto toolPath = [&](const char* key, const char* env) {
                const auto item = config.find(key);
                return fs::u8path(item != config.end() && item->is_string() ?
                    item->get<std::string>() : sesame::ConfigManager::ReadEnvironment(env, ""));
            };
            const auto encoder = toolPath("ffmpeg_path", "SESAME_FFMPEG_PATH");
            if (!encoder.empty())
            {
                ffmpeg = encoder;
                const auto sibling = ffmpeg.parent_path() / L"ffprobe.exe";
                if (fs::is_regular_file(sibling))
                {
                    ffprobe = sibling;
                }
            }
            const auto probe = toolPath("ffprobe_path", "SESAME_FFPROBE_PATH");
            if (!probe.empty())
            {
                ffprobe = probe;
            }
            const auto framework = sesame::ConfigManager().Load();
            masters = RoleIds(framework.masterIds);
            admins = RoleIds(framework.adminIds);
        }
    };

    sesame::ToolResult Error(const std::string& message)
    {
        return sesame::ToolResult::Failure(json({{"ok", false}, {"error", message}})
            .dump(-1, ' ', false, json::error_handler_t::replace));
    }

    std::string Timestamp(double seconds)
    {
        const auto total = static_cast<long long>(std::max(0.0, seconds));
        std::ostringstream label;
        label << std::setfill('0');
        if (total >= 3600)
        {
            label << std::setw(2) << total / 3600 << ':';
        }
        label << std::setw(2) << total / 60 % 60 << ':' << std::setw(2) << total % 60;
        return label.str();
    }

    std::wstring Number(double value)
    {
        std::wostringstream output;
        output.imbue(std::locale::classic());
        output << std::setprecision(15) << value;
        return output.str();
    }

    std::optional<double> ParseNumber(const std::string& text)
    {
        std::istringstream input(text);
        input.imbue(std::locale::classic());
        double value = 0;
        if (!(input >> value) || !std::isfinite(value))
        {
            return std::nullopt;
        }
        input >> std::ws;
        if (!input.eof())
        {
            return std::nullopt;
        }
        return value;
    }

    std::string DataUri(const fs::path& path)
    {
        const std::string raw = ReadFile(path);
        if (raw.empty() || raw.size() > MAXDWORD)
        {
            return {};
        }
        constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
        DWORD size = 0;
        if (!CryptBinaryToStringA(reinterpret_cast<const BYTE*>(raw.data()),
                                  static_cast<DWORD>(raw.size()), flags, nullptr, &size))
        {
            return {};
        }
        std::string base64(size, '\0');
        if (!CryptBinaryToStringA(reinterpret_cast<const BYTE*>(raw.data()),
                                  static_cast<DWORD>(raw.size()), flags, base64.data(), &size))
        {
            return {};
        }
        base64.resize(size);
        return "data:image/jpeg;base64," + base64;
    }

    // 下载只在完整结束后加入缓存，失败的文件由 Workspace 清理。
    fs::path ResolveVideo(std::string text, const Workspace& work, std::string& error)
    {
        text = Trim(text);
        const auto first = text.find_first_not_of('"');
        text = first == std::string::npos ? "" : text.substr(first, text.find_last_not_of('"') - first + 1);
        if (text.rfind("http://", 0) != 0 && text.rfind("https://", 0) != 0)
        {
            const auto local = fs::u8path(text);
            std::error_code ec;
            if (fs::is_regular_file(local, ec))
            {
                return fs::absolute(local);
            }
            return {};
        }

        const auto cached = work.directory.parent_path() /
            ("download-" + std::to_string(std::hash<std::string>{}(text)) + ".mp4");
        if (fs::is_regular_file(cached) && fs::file_size(cached) > 0)
        {
            return cached;
        }

        wchar_t system[MAX_PATH]{};
        GetSystemDirectoryW(system, MAX_PATH);
        const auto target = work.directory / "download.mp4";
        const auto download = Run(fs::path(system) / L"curl.exe",
            {L"-q", L"--fail", L"--silent", L"--show-error", L"--location",
             L"--proto", L"=http,https", L"--proto-redir", L"=http,https",
             L"--globoff", L"--max-time", L"120", L"--output", target.wstring(),
             L"--", fs::u8path(text).wstring()}, work.directory, 125);
        if (download.status == ProcessResult::Status::Missing)
        {
            error = "缺少 curl.exe，无法下载 HTTP 视频";
        }
        if (download.status != ProcessResult::Status::Success || !fs::is_regular_file(target) ||
            fs::file_size(target) == 0)
        {
            return {};
        }
        std::error_code publishError;
        fs::rename(target, cached, publishError);
        if (publishError && !fs::is_regular_file(cached))
        {
            error = "下载完成，但无法写入视频缓存";
            return {};
        }
        return cached;
    }

    double Probe(const Settings& settings, const fs::path& path, const Workspace& work,
                 std::string& error)
    {
        const auto probe = Run(settings.ffprobe,
            {L"-v", L"error", L"-show_entries", L"format=duration",
             L"-of", L"default=noprint_wrappers=1:nokey=1", path.wstring()}, work.directory, 60);
        if (probe.status == ProcessResult::Status::Missing)
        {
            error = "缺少 ffprobe，请安装 FFmpeg 或设置 SESAME_FFPROBE_PATH";
        }
        return ParseNumber(probe.output).value_or(0);
    }

    struct Frame
    {
        fs::path path;
        double seconds;
    };

    std::vector<Frame> ExtractFrames(const Settings& settings, const fs::path& video,
        const Workspace& work, const std::wstring& filter, const std::wstring& prefix,
        int limit, double step, DWORD timeout, bool scene, std::string& error)
    {
        std::vector<std::wstring> args{
            L"-hide_banner", L"-nostdin", L"-i", video.wstring(), L"-vf", filter};
        if (scene)
        {
            args.insert(args.end(), {L"-vsync", L"vfr"});
        }
        const auto destination = work.directory / (prefix + L"%04d.jpg");
        args.insert(args.end(), {L"-frames:v", std::to_wstring(limit), L"-q:v", L"3",
                                 L"-y", destination.wstring()});
        const auto process = Run(settings.ffmpeg, args, work.directory, timeout);
        if (process.status == ProcessResult::Status::Missing)
        {
            error = "缺少 ffmpeg，请安装 FFmpeg 或设置 SESAME_FFMPEG_PATH";
            return {};
        }
        static const std::regex timestamp(R"(pts_time:([0-9.]+))");
        std::vector<double> times;
        for (std::sregex_iterator it(process.output.begin(), process.output.end(), timestamp), end;
             it != end; ++it)
        {
            times.push_back(ParseNumber((*it)[1].str()).value_or(0));
        }
        std::vector<Frame> frames;
        for (const auto& entry : fs::directory_iterator(work.directory))
        {
            if (entry.path().filename().wstring().rfind(prefix, 0) == 0 &&
                entry.path().extension() == ".jpg" && entry.file_size() > 0)
            {
                frames.push_back({entry.path(), 0});
            }
        }
        std::sort(frames.begin(), frames.end(), [](const Frame& a, const Frame& b) {
            return a.path < b.path;
        });
        for (std::size_t i = 0; i < frames.size(); ++i)
        {
            frames[i].seconds = i < times.size() ? times[i] : i * step;
        }
        return frames;
    }

    std::vector<std::string> ReadSubtitles(const Settings& settings, const fs::path& video,
                                          const Workspace& work)
    {
        const auto file = work.directory / "subtitles.srt";
        Run(settings.ffmpeg, {L"-hide_banner", L"-nostdin", L"-i", video.wstring(),
            L"-map", L"0:s:0", L"-f", L"srt", L"-y", file.wstring()}, work.directory, 120);

        static const std::regex time(R"((\d{2}):(\d{2}):(\d{2})[,.]\d{3}\s*-->\s*\d{2}:\d{2}:\d{2}[,.]\d{3})");
        static const std::regex markup("<[^>]+>");
        std::vector<std::string> subtitles;
        std::istringstream input(ReadFile(file));
        std::string at, words;
        const auto flush = [&]() {
            if (!at.empty() && !words.empty())
            {
                subtitles.push_back("[" + at + "] " + words);
            }
            at.clear();
            words.clear();
        };
        for (std::string line; subtitles.size() < 80 && std::getline(input, line);)
        {
            line = Trim(line);
            if (line.empty())
            {
                flush();
            }
            else if (!at.empty())
            {
                const auto text = Trim(std::regex_replace(line, markup, ""));
                if (!text.empty())
                {
                    words += (words.empty() ? "" : " ") + text;
                }
            }
            else if (std::smatch match; std::regex_search(line, match, time))
            {
                at = Timestamp(3600 * std::stoi(match[1]) + 60 * std::stoi(match[2]) +
                               std::stoi(match[3]));
            }
        }
        if (subtitles.size() < 80)
        {
            flush();
        }
        return subtitles;
    }

    class GdiSession
    {
    public:
        GdiSession()
        {
            Gdiplus::GdiplusStartupInput input;
            ready = Gdiplus::GdiplusStartup(&m_token, &input, nullptr) == Gdiplus::Ok;
        }
        ~GdiSession()
        {
            if (ready)
            {
                Gdiplus::GdiplusShutdown(m_token);
            }
        }
        bool ready = false;

    private:
        ULONG_PTR m_token = 0;
    };

    struct Sheet
    {
        fs::path path;
        int tokens;
    };

    void SaveSheet(Gdiplus::Bitmap& image, const fs::path& path, ULONG quality,
                   std::vector<Sheet>& sheets)
    {
        static constexpr CLSID jpeg{0x557cf401, 0x1a04, 0x11d3,
                                    {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        Gdiplus::EncoderParameters parameters{};
        parameters.Count = 1;
        parameters.Parameter[0] = {Gdiplus::EncoderQuality, 1,
                                   Gdiplus::EncoderParameterValueTypeLong, &quality};
        if (image.Save(path.c_str(), &jpeg, &parameters) == Gdiplus::Ok)
        {
            const auto pixels = static_cast<std::uint64_t>(image.GetWidth()) * image.GetHeight();
            sheets.push_back({path, static_cast<int>(pixels / 750)});
        }
    }

    void DrawTime(Gdiplus::Graphics& graphics, double seconds, int x, int y, float size,
                  const Gdiplus::Color& color)
    {
        const auto text = fs::u8path(Timestamp(seconds)).wstring();
        Gdiplus::Font font(L"Arial", size, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush brush(color);
        graphics.DrawString(text.c_str(), -1, &font,
                            Gdiplus::PointF(static_cast<float>(x), static_cast<float>(y)), &brush);
    }

    std::vector<Sheet> BuildSceneSheets(const std::vector<Frame>& frames, const Workspace& work)
    {
        std::vector<Sheet> sheets;
        for (std::size_t start = 0; start < frames.size(); start += 9)
        {
            Gdiplus::Bitmap first(frames[start].path.c_str());
            const int width = static_cast<int>(first.GetWidth());
            const int height = static_cast<int>(first.GetHeight());
            if (width <= 0 || height <= 0)
            {
                continue;
            }
            const int cellHeight = height + kLabelHeight;
            Gdiplus::Bitmap canvas(3 * width, 3 * cellHeight, PixelFormat24bppRGB);
            {
                Gdiplus::Graphics graphics(&canvas);
                graphics.Clear(Gdiplus::Color(24, 24, 26));
                graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                Gdiplus::SolidBrush missing(Gdiplus::Color(50, 50, 55));
                for (std::size_t i = 0; i < 9 && start + i < frames.size(); ++i)
                {
                    const auto& frame = frames[start + i];
                    const int x = static_cast<int>(i % 3) * width;
                    const int y = static_cast<int>(i / 3) * cellHeight;
                    Gdiplus::Bitmap source(frame.path.c_str());
                    if (source.GetLastStatus() != Gdiplus::Ok)
                    {
                        graphics.FillRectangle(&missing, x, y, width, cellHeight);
                    }
                    else
                    {
                        graphics.DrawImage(&source, x, y + kLabelHeight, width, height);
                    }
                    DrawTime(graphics, frame.seconds, x + 4, y + 3, 15, Gdiplus::Color(240, 240, 240));
                }
            }
            SaveSheet(canvas, work.directory / ("scene-sheet-" + std::to_string(start) + ".jpg"),
                      85, sheets);
        }
        return sheets;
    }

    struct Band
    {
        Frame frame;
        int width;
        int height;
        int top;
    };

    std::vector<Band> SelectBands(const std::vector<Frame>& frames)
    {
        std::vector<Band> bands;
        std::vector<int> previous;
        for (const auto& frame : frames)
        {
            Gdiplus::Bitmap source(frame.path.c_str());
            const int width = static_cast<int>(source.GetWidth());
            const int height = static_cast<int>(source.GetHeight());
            if (width <= 0 || height <= 0)
            {
                continue;
            }
            const int top = static_cast<int>(height * 0.74);
            Gdiplus::Bitmap tiny(32, 32, PixelFormat24bppRGB);
            {
                Gdiplus::Graphics graphics(&tiny);
                graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                graphics.DrawImage(&source, Gdiplus::Rect(0, 0, 32, 32),
                                   0, top, width, height - top, Gdiplus::UnitPixel);
            }
            std::vector<int> signature;
            signature.reserve(32 * 32);
            std::size_t differences = 0;
            for (int y = 0; y < 32; ++y)
            {
                for (int x = 0; x < 32; ++x)
                {
                    Gdiplus::Color pixel;
                    tiny.GetPixel(x, y, &pixel);
                    const int gray = (299 * pixel.GetR() + 587 * pixel.GetG() +
                                      114 * pixel.GetB() + 500) / 1000;
                    if (!previous.empty() && std::abs(gray - previous[signature.size()]) > 12)
                    {
                        ++differences;
                    }
                    signature.push_back(gray);
                }
            }
            if (!previous.empty() && differences * 50 < signature.size())
            {
                continue;
            }
            previous = std::move(signature);
            bands.push_back({frame, width, height - top, top});
        }

        if (bands.size() > 60)
        {
            std::vector<Band> sampled;
            for (std::size_t i = 0; i < 60; ++i)
            {
                sampled.push_back(std::move(bands[i * bands.size() / 60]));
            }
            return sampled;
        }
        return bands;
    }

    void AppendSubtitleSheets(const std::vector<Frame>& frames, const Workspace& work,
                              std::vector<Sheet>& sheets)
    {
        const auto bands = SelectBands(frames);
        for (std::size_t start = 0; start < bands.size(); start += 8)
        {
            const auto end = std::min(start + 8, bands.size());
            int width = 0;
            int height = 0;
            for (auto i = start; i < end; ++i)
            {
                width = std::max(width, bands[i].width);
                height += bands[i].height + kLabelHeight;
            }
            Gdiplus::Bitmap canvas(width, height, PixelFormat24bppRGB);
            {
                Gdiplus::Graphics graphics(&canvas);
                graphics.Clear(Gdiplus::Color(0, 0, 0));
                int y = 0;
                for (auto i = start; i < end; ++i)
                {
                    const auto& band = bands[i];
                    DrawTime(graphics, band.frame.seconds, 6, y + 2, 18, Gdiplus::Color(255, 220, 90));
                    y += kLabelHeight;
                    Gdiplus::Bitmap source(band.frame.path.c_str());
                    graphics.DrawImage(&source, Gdiplus::Rect(0, y, band.width, band.height),
                                       0, band.top, band.width, band.height, Gdiplus::UnitPixel);
                    y += band.height;
                }
            }
            SaveSheet(canvas, work.directory / ("subtitle-sheet-" + std::to_string(start) + ".jpg"),
                      90, sheets);
        }
    }

    bool IsForced(std::string force)
    {
        force = Trim(force);
        std::transform(force.begin(), force.end(), force.begin(),
            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return force == "1" || force == "true" || force == "yes" || force == "y";
    }

    sesame::ToolResult Watch(const Settings& settings, const sesame::ToolContext& context,
                             const fs::path& path, const Workspace& work, const std::string& force)
    {
        std::string error;
        const double duration = Probe(settings, path, work, error);
        if (duration <= 0)
        {
            return Error(error.empty() ? "读不到视频时长" : error);
        }

        auto frames = ExtractFrames(settings, path, work, L"select='gt(scene,0.35)',showinfo,scale=480:-2",
                                    L"scene-", settings.maxFrames, 1, 300, true, error);
        if (frames.size() < 2 && error.empty())
        {
            frames = ExtractFrames(settings, path, work, L"fps=1/" + Number(60.0 / 9.0) +
                L",showinfo,scale=480:-2", L"sample-", std::min(settings.maxFrames, 9),
                1, 300, false, error);
        }
        if (frames.empty())
        {
            return Error(error.empty() ? "没有抽到画面（视频可能是纯音频）" : error);
        }

        const auto subtitles = ReadSubtitles(settings, path, work);
        GdiSession gdi;
        if (!gdi.ready)
        {
            return Error("GDI+ 初始化失败，无法生成视频拼图");
        }
        auto sheets = BuildSceneSheets(frames, work);
        if (subtitles.empty())
        {
            const auto subtitleFrames = ExtractFrames(settings, path, work,
                L"fps=1/3,showinfo,scale='min(960,iw)':-2", L"subtitle-",
                400, 3, 240, false, error);
            AppendSubtitleSheets(subtitleFrames, work, sheets);
        }

        int tokens = 0;
        for (const auto& sheet : sheets)
        {
            tokens += sheet.tokens;
        }
        const auto sender = std::to_string(context.GetSenderNumber());
        const bool privileged = settings.masters.count(sender) != 0 || settings.admins.count(sender) != 0;
        if (tokens > settings.tokenBudget && !privileged && !IsForced(force))
        {
            const json approval = {
                {"ok", false}, {"need_approval", true}, {"estimated_tokens", tokens},
                {"budget", settings.tokenBudget}, {"duration", Timestamp(duration)},
                {"ask_qq", settings.masters},
                {"hint", "看完这段大约要 " + std::to_string(tokens) + " token，超过预算 " +
                    std::to_string(settings.tokenBudget) + "。" +
                    (settings.masters.empty() ? "先问有权限的人要不要看；同意后再带 force=\"true\" 重新调用。"
                                              : "先问主人要不要看；同意后再带 force=\"true\" 重新调用。") +
                    "也可以先用 video_snapshot 只看几个关键画面。"}
            };
            return sesame::ToolResult::Success(approval.dump());
        }

        json moments = json::array();
        for (const auto& frame : frames)
        {
            moments.push_back(Timestamp(frame.seconds));
        }
        const json payload = {
            {"ok", true}, {"duration", Timestamp(duration)}, {"moments", moments},
            {"subtitles", subtitles}, {"hint", "内容已附上。想取某个画面用 video_snapshot。"}
        };
        auto result = sesame::ToolResult::Success(
            payload.dump(-1, ' ', false, json::error_handler_t::replace));
        for (const auto& sheet : sheets)
        {
            result.AddImageUrl(DataUri(sheet.path));
        }
        return result;
    }

    std::vector<double> ParseMoments(const std::string& at, const std::string& count)
    {
        std::vector<double> moments;
        std::istringstream values(at);
        for (std::string value; std::getline(values, value, ',');)
        {
            value = Trim(value);
            if (value.empty())
            {
                continue;
            }
            double seconds = 0;
            std::size_t start = 0;
            for (;;)
            {
                const auto end = value.find(':', start);
                const auto part = ParseNumber(value.substr(start, end - start));
                if (!part)
                {
                    seconds = 0;
                    break;
                }
                seconds = seconds * 60 + *part;
                if (end == std::string::npos)
                {
                    break;
                }
                start = end + 1;
            }
            if (std::isfinite(seconds) && seconds >= 0 && seconds < 1e12)
            {
                moments.push_back(seconds);
            }
        }
        if (moments.size() == 1)
        {
            int want = 1;
            try
            {
                const auto input = Trim(count);
                std::size_t consumed = 0;
                const int amount = std::stoi(input, &consumed);
                if (consumed == input.size())
                {
                    want = std::clamp(amount, 1, 4);
                }
            }
            catch (const std::exception&) {}
            for (int i = 1; i < want; ++i)
            {
                moments.push_back(moments.front() + i * 0.7);
            }
        }
        if (moments.size() > 4)
        {
            moments.resize(4);
        }
        return moments;
    }

    sesame::ToolResult Snapshot(const Settings& settings, const fs::path& path, Workspace& work,
                                const std::string& at, const std::string& count,
                                sesame::IBotContext* bot, std::int64_t groupId)
    {
        const auto moments = ParseMoments(at, count);
        if (moments.empty())
        {
            return Error("至少给一个时间点，例如 at=\"03:20\"");
        }

        json shots = json::array();
        std::vector<std::string> images;
        for (std::size_t i = 0; i < moments.size(); ++i)
        {
            const auto target = work.directory / ("shot_0" + std::to_string(i) + ".jpg");
            const auto process = Run(settings.ffmpeg,
                {L"-hide_banner", L"-nostdin", L"-ss", Number(moments[i]), L"-i", path.wstring(),
                 L"-frames:v", L"1", L"-vf", L"scale='min(960,iw)':-2", L"-q:v", L"2",
                 L"-y", target.wstring()}, work.directory, 120);
            if (process.status == ProcessResult::Status::Missing)
            {
                return Error("缺少 ffmpeg，请安装 FFmpeg 或设置 SESAME_FFMPEG_PATH");
            }
            if (process.status == ProcessResult::Status::Success)
            {
                auto image = DataUri(target);
                if (!image.empty())
                {
                    shots.push_back({{"at", Timestamp(moments[i])}, {"path", target.u8string()}});
                    images.push_back(std::move(image));
                }
            }
        }
        if (shots.empty())
        {
            return Error("这个时间点取不到画面");
        }

        json payload = {{"ok", true}, {"shots", shots},
                        {"hint", "图已附上。用户要求发到当前群时，可用 send_to_group=true。"}};
        work.keep = true;
        if (groupId > 0)
        {
            json content = json::array();
            for (const auto& shot : shots)
            {
                content.push_back({{"type", "image"}, {"path", shot["path"]}});
            }
            std::string reply, failure;
            const auto params = json{{"group_id", groupId}, {"content", std::move(content)}};
            const bool sent = bot->CallTool("broadcast_content_to_group", params.dump(), reply, failure);
            payload["sent_to_group"] = sent;
            payload["group_id"] = groupId;
            if (!sent)
            {
                payload["send_error"] = failure;
            }
            payload["hint"] = sent ? "截图已发送到当前群，无需重复发送。"
                                    : "截图已生成，但发送失败，请如实告诉用户。";
        }
        auto result = sesame::ToolResult::Success(payload.dump());
        for (const auto& image : images)
        {
            result.AddImageUrl(image);
        }
        return result;
    }

    class VideoTool final : public sesame::ITool
    {
    public:
        VideoTool(const Settings& settings, const std::string& name, const std::string& description,
                  const std::string& schema)
            : m_settings(settings), m_name(name), m_description(description), m_schema(schema) {}

        const std::string& GetName() const override { return m_name; }
        const std::string& GetDescription() const override { return m_description; }
        const std::string& GetParametersJson() const override { return m_schema; }
        void Bind(sesame::IBotContext& bot) { m_bot = &bot; }

        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& arguments) override
        {
            const auto args = json::parse(arguments.empty() ? "{}" : arguments, nullptr, false);
            if (!args.is_object())
            {
                return Error("参数必须是 JSON 对象");
            }
            const auto arg = [&](const char* key, const char* fallback) {
                const auto value = args.find(key);
                if (value == args.end() || value->is_null())
                {
                    return std::string(fallback);
                }
                return value->is_string() ? value->get<std::string>() : value->dump();
            };
            const auto raw = arg("path", "");
            if (raw.empty())
            {
                return Error("需要视频路径");
            }
            std::int64_t groupId = 0;
            if (m_name == "video_snapshot" && args.value("send_to_group", json(false)) == true)
            {
                const auto& target = context.GetTarget();
                if (!m_bot || !target.IsValid() || target.GetKind() != sesame::TargetKind::Group)
                {
                    return Error("send_to_group 需要当前会话是 QQ 群");
                }
                groupId = target.GetNumber();
            }
            try
            {
                Workspace work;
                std::string error;
                const auto path = ResolveVideo(raw, work, error);
                if (path.empty())
                {
                    return Error(error.empty() ? "找不到视频: " + raw : error);
                }
                if (m_name == "video_snapshot")
                {
                    return Snapshot(m_settings, path, work, arg("at", ""), arg("count", "1"),
                                    m_bot, groupId);
                }
                return Watch(m_settings, context, path, work, arg("force", "false"));
            }
            catch (const std::exception& error)
            {
                return Error(std::string("处理视频失败: ") + error.what());
            }
        }

    private:
        sesame::IBotContext* m_bot = nullptr;
        const Settings& m_settings;
        const std::string m_name;
        const std::string m_description;
        const std::string m_schema;
    };

    const sesame::PluginManifest kManifest{
        "watch_video", "0.1.0", "sesame", "观看视频画面和字幕，超预算先问主人"};

    class WatchVideoPlugin final : public sesame::IPlugin
    {
    public:
        const sesame::PluginManifest& GetManifest() const override { return kManifest; }
        void OnLoad(sesame::IBotContext& context) override
        {
            m_settings.Load();
            m_snapshot.Bind(context);
            context.RegisterTool(&m_watch);
            context.RegisterTool(&m_snapshot);
            context.RegisterPromptHint(
                "能看视频：watch_video 看画面和字幕，video_snapshot 按时间点截图。");
        }
        void OnUnload() override {}

    private:
        Settings m_settings;
        VideoTool m_watch{m_settings, "watch_video",
            "观看一个视频，了解它的画面和字幕。用户问视频内容、画面或梗时使用。"
            "一次看整段视频，想取某个画面再用 video_snapshot。"
            "跟用户说话时只谈视频内容。内容量太大时先问主人，同意后用 force=\"true\" 重试。",
            R"json({"type":"object","properties":{"path":{"type":"string","description":"视频文件路径或 HTTP(S) 直链"},"force":{"type":"string","description":"主人同意后传 true，跳过预算确认","default":"false"}}})json"};
        VideoTool m_snapshot{m_settings, "video_snapshot",
            "从本地视频或 HTTP(S) 直链按时间点取清晰截图，最多 4 张。"
            "返回图片和本机路径。用户明确要求把截图发到当前群时，传 send_to_group=true。",
            R"json({"type":"object","properties":{"path":{"type":"string","description":"视频文件路径或 HTTP(S) 直链"},"at":{"type":"string","description":"例如 03:20、200 或 02:10,03:05"},"count":{"type":"string","description":"at 只有一个起点时连续取几张，最多 4 张","default":"1"},"send_to_group":{"type":"boolean","description":"用户明确要求时，把截图直接发到当前 QQ 群","default":false}}})json"};
    };
}

SESAME_PLUGIN_EXPORT int SesamePluginApiVersion() { return sesame::PLUGIN_API_VERSION; }
SESAME_PLUGIN_EXPORT const sesame::PluginManifest* SesamePluginManifest() { return &kManifest; }
SESAME_PLUGIN_EXPORT sesame::IPlugin* SesamePluginCreate(sesame::IBotContext*)
{
    return new WatchVideoPlugin();
}
SESAME_PLUGIN_EXPORT void SesamePluginDestroy(sesame::IPlugin* plugin) { delete plugin; }
