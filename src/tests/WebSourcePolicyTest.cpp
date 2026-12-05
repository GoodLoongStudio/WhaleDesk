// Ensures Web wallpaper source checks match what the Web runtime actually
// accepts: credential-free HTTPS URLs and existing local .html/.htm entry
// files (including extracted .mdwall/.wdwall runtime="web" packages).
#include "whaledesk/WhaleWebSourcePolicy.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

namespace whaledesk::web_policy {
namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL  %s\n", what.c_str());
    }
}

bool VerdictStillMoves() {
    return IsWebWallpaperSourceAvailable(fs::path(L"https://example.com/wallpaper")) &&
           !IsWebWallpaperSourceAvailable(fs::path(L"http://example.com/wallpaper"));
}

struct TempDirGuard {
    fs::path root;
    explicit TempDirGuard(fs::path path) : root(std::move(path)) {
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

} // namespace
} // namespace whaledesk::web_policy

int wmain() {
    using namespace whaledesk::web_policy;

    if (!VerdictStillMoves()) {
        std::printf("\n[FAIL] 反空洞自检没通过: Web 源可用性判定恒返回同一答案\n");
        return 1;
    }
    std::printf("  [PASS] 反空洞自检: HTTPS 可用与 HTTP 拒绝分离\n");
    ++g_checks;

    // 1. Remote URL validation keeps existing trust rules intact.
    {
        Check(IsTrustedHttpsUrl(L"https://example.com/wallpaper"), "接受标准 HTTPS");
        Check(IsTrustedHttpsUrl(L"  HTTPS://Example.COM/path?a=1  "), "接受带前后空白与大写的 HTTPS");
        Check(!IsTrustedHttpsUrl(L"http://example.com/wallpaper"), "拒绝明文 HTTP");
        Check(!IsTrustedHttpsUrl(L"https://user:pass@example.com/wallpaper"), "拒绝含凭据的 HTTPS");
        Check(!IsTrustedHttpsUrl(L"https://bad host/wallpaper"), "拒绝含空白字符的主机");
        Check(!IsTrustedHttpsUrl(L"https://"), "拒绝空主机");

        Check(IsWebWallpaperSourceAvailable(fs::path(L"https://example.com/wallpaper")),
              "Web 源可用性接受可信 HTTPS");
        Check(!IsWebWallpaperSourceAvailable(fs::path(L"https://user:pass@example.com/wallpaper")),
              "Web 源可用性继续拒绝含凭据 HTTPS");
        Check(!IsWebWallpaperSourceAvailable(fs::path(L"javascript:alert(1)")), "拒绝 javascript: URI");
        Check(!IsWebWallpaperSourceAvailable(fs::path(L"file:///C:/index.html")), "拒绝 file:// URI");
        Check(!IsWebWallpaperSourceAvailable(fs::path(L"data:text/html,hi")), "拒绝 data: URI");
        Check(!IsWebWallpaperSourceAvailable(fs::path(L"")), "拒绝空源");
    }

    // 2. Local .html / .htm package entries are accepted when present on disk.
    {
        const TempDirGuard temp(fs::temp_directory_path() / L"WhaleDesK-WebSourcePolicyTest");
        const fs::path packageDir = temp.root / L"Dafeiyu3D.mdwall";
        const fs::path wdwallDir = temp.root / L"Sample.wdwall";
        std::error_code ec;
        fs::create_directories(packageDir, ec);
        fs::create_directories(wdwallDir, ec);

        const fs::path htmlEntry = packageDir / L"index.html";
        const fs::path htmEntry = wdwallDir / L"MAIN.HTM";
        const fs::path pngFile = packageDir / L"preview.png";
        const fs::path htmlAsDir = packageDir / L"dir.html";
        fs::create_directories(htmlAsDir, ec);

        {
            std::ofstream out(htmlEntry, std::ios::binary);
            out << "<!doctype html><html></html>";
        }
        {
            std::ofstream out(htmEntry, std::ios::binary);
            out << "<!doctype html><html></html>";
        }
        {
            std::ofstream out(pngFile, std::ios::binary);
            out << "png";
        }

        Check(IsWebWallpaperSourceAvailable(htmlEntry), "接受存在的 .mdwall 本地 index.html");
        Check(IsWebWallpaperSourceAvailable(htmEntry), "接受存在的大小写无关 .HTM 本地入口");
        Check(!IsWebWallpaperSourceAvailable(packageDir / L"missing.html"), "拒绝不存在的本地 HTML");
        Check(!IsWebWallpaperSourceAvailable(htmlAsDir), "拒绝同名 .html 目录");
        Check(!IsWebWallpaperSourceAvailable(pngFile), "拒绝非 HTML 本地文件");
        Check(!IsWebWallpaperSourceAvailable(packageDir), "拒绝裸包目录路径（必须是 HTML 入口）");
    }

    std::printf("\nWebSourcePolicyTest: %d/%d PASSED\n", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
