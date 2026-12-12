#pragma once
#include "include/cef_parser.h"
#include "include/cef_scheme.h"
#include "include/cef_resource_handler.h"
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>

namespace bundle
{
namespace fs = std::filesystem;
// Each renderer serves one bundle in-process. A common secure origin lets the
// player mix its own media without relaxing file:// access or opening a port.
constexpr char origin[] = "https://document.invalid/";

class Asset final : public CefResourceHandler
{
    fs::path root;
    std::ifstream stream;
    CefString mime;
    int64_t size = 0, start = 0, end = 0;
    bool partial = false;

    bool seekRange(const std::string &range)
    {
        end = size;
        if (range.empty())
            return true;
        if (range.rfind("bytes=", 0) != 0 || size <= 0)
            return false;
        const auto dash = range.find('-', 6);
        if (dash == std::string::npos)
            return false;
        auto parse = [](const char *a, const char *b, int64_t &v) {
            auto result = std::from_chars(a, b, v);
            return result.ec == std::errc{} && result.ptr == b && v >= 0;
        };
        const auto text = range.data();
        if (dash > 6 && !parse(text + 6, text + dash, start))
            return false;
        if (dash + 1 < range.size())
        {
            int64_t last;
            if (!parse(text + dash + 1, text + range.size(), last))
                return false;
            if (dash == 6)
                start = std::max<int64_t>(size - last, 0);
            else if (last < size)
                end = last + 1;
        }
        else if (dash == 6)
            return false;
        partial = true;
        return start < end;
    }

  public:
    explicit Asset(const fs::path &dir) : root(dir) {}
    bool Open(CefRefPtr<CefRequest> request, bool &handle, CefRefPtr<CefCallback>) override
    {
        handle = true;
        const auto url = request->GetURL().ToString();
        if (url.rfind(origin, 0) != 0 || request->GetMethod() != "GET")
            return false;
        auto path = url.substr(sizeof(origin) - 1);
        path = path.substr(0, path.find_first_of("?#"));
        auto name = CefURIDecode(path, true, static_cast<cef_uri_unescape_rule_t>(
            UU_NORMAL | UU_SPACES | UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS)).ToString();
        if (name.empty() || name.find_first_of(":\\") != std::string::npos || name.find('\0') != std::string::npos)
            return false;
        std::error_code ec;
        const auto file = fs::canonical(root / fs::u8path(name), ec);
        if (ec)
            return false;
        const auto relative = file.lexically_relative(root);
        if (relative.empty() || *relative.begin() == ".." || !fs::is_regular_file(file, ec))
            return false;
        stream.open(file, std::ios::binary | std::ios::ate);
        if (!stream)
            return false;
        size = stream.tellg();
        auto range = request->GetHeaderByName("Range").ToString();
        if (!seekRange(range))
            return false;
        stream.seekg(start);
        auto ext = file.extension().u8string();
        if (!ext.empty())
            mime = CefGetMimeType(ext.substr(1));
        return size >= 0 && stream.good();
    }
    void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t &length, CefString &) override
    {
        response->SetStatus(partial ? 206 : 200);
        response->SetStatusText(partial ? "Partial Content" : "OK");
        if (partial)
        {
            auto value = "bytes " + std::to_string(start) + "-" + std::to_string(end - 1) + "/" + std::to_string(size);
            response->SetHeaderByName("Content-Range", value, true);
        }
        response->SetMimeType(mime.empty() ? CefString("application/octet-stream") : mime);
        response->SetHeaderByName("Accept-Ranges", "bytes", true);
        length = end - start;
    }
    bool Skip(int64_t count, int64_t &skipped, CefRefPtr<CefResourceSkipCallback>) override
    {
        skipped = -2;
        const int64_t position = stream.tellg();
        // CEF can ask to skip the original offset after a 206 response.
        // Open has already positioned the stream there.
        if (partial && position == start && count == start)
        {
            skipped = count;
            return true;
        }
        if (position < 0 || count < 0 || count > end - position || !stream.seekg(count, std::ios::cur))
            return false;
        skipped = count;
        return true;
    }
    bool Read(void *out, int count, int &read, CefRefPtr<CefResourceReadCallback>) override
    {
        const int64_t position = stream.tellg();
        if (position < 0 || position >= end)
        {
            read = 0;
            return false;
        }
        stream.read(static_cast<char *>(out), std::min<int64_t>(count, end - position));
        read = int(stream.gcount());
        return read > 0;
    }
    void Cancel() override {}
    IMPLEMENT_REFCOUNTING(Asset);
};

class Factory final : public CefSchemeHandlerFactory
{
    fs::path root;

  public:
    explicit Factory(const fs::path &dir) : root(dir) {}
    CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString &,
                                         CefRefPtr<CefRequest>) override
    {
        return new Asset(root);
    }
    IMPLEMENT_REFCOUNTING(Factory);
};

inline bool mount(std::string &url)
{
    if (url.rfind("file:", 0) == 0)
        return true; // Existing standalone stage.html bundles keep their file origin.
    auto end = url.rfind("stage.html");
    if (end == std::string::npos)
        return false;
    std::error_code ec;
    auto root = fs::canonical(fs::u8path(url.substr(0, end)), ec);
    if (ec || !CefRegisterSchemeHandlerFactory("https", "document.invalid", new Factory(root)))
        return false;
    url = origin + url.substr(end);
    return true;
}
} // namespace bundle
