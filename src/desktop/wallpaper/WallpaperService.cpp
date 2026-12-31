#include "whaledesk/WallpaperService.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/BuiltinWallpaperCatalog.h"
#include "whaledesk/WhaleContentDefinitionLoader.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleContentPackageManager.h"
#include "whaledesk/WhaleContentArchive.h"
#include "whaledesk/WhaleSceneSerializer.h"
#include "whaledesk/UnicodeProfileFile.h"

#include "whaledesk/WallpaperMonitorAssignments.h"
#include "whaledesk/WallpaperPackage.h"
#include "whaledesk/WallpaperRuntimeControl.h"
#include "whaledesk/RuntimeLogger.h"

#include <windows.h>

#include <filesystem>
#include <iterator>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk::desktop {
namespace {

fs::path LocalWhaleDesKDirectory() {
    return paths::EnsureStateRoot();
}

std::wstring ReadProfile(const fs::path& path, const wchar_t* key, const wchar_t* fallback = L"") {
    std::vector<wchar_t> buffer(32768);
    GetPrivateProfileStringW(L"Wallpaper", key, fallback, buffer.data(),
                             static_cast<DWORD>(buffer.size()), path.c_str());
    return buffer.data();
}

WallpaperServiceResult EnsureWallpaperProfileUnicode(const fs::path& config) {
    std::wstring error;
    if (text::EnsureUtf16LeProfileFile(config, &error)) return {true, {}};
    whaledesk::log::Error(L"WallpaperService", L"wallpaper.ini Unicode 初始化失败: " + error);
    return {false, error.empty() ? L"无法初始化 Unicode 壁纸配置。" : std::move(error)};
}

WallpaperServiceResult PersistWallpaperSelection(
    std::wstring_view scene,
    const fs::path& imageOrWebSource,
    const fs::path& videoSource,
    std::wstring_view contentSource = {}) {
    const fs::path config = LocalWhaleDesKDirectory() / L"wallpaper.ini";
    bool ok = true;
    {
        text::ScopedProfileFileLock lock(config);
        const auto unicodeReady = EnsureWallpaperProfileUnicode(config);
        if (!unicodeReady.success) return unicodeReady;
        text::FlushProfileCache(config);

        wchar_t layoutBuf[64]{};
        GetPrivateProfileStringW(L"Wallpaper", L"Layout", L"span", layoutBuf, static_cast<DWORD>(std::size(layoutBuf)), config.c_str());
        const std::wstring currentLayout(layoutBuf);

        const std::wstring sceneText(scene);
        const std::wstring imageText = imageOrWebSource.wstring();
        const std::wstring videoText = videoSource.wstring();
        const std::wstring contentText(contentSource);
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Enabled", L"1", config.c_str()) != FALSE && ok;
        if (currentLayout.empty() || _wcsicmp(currentLayout.c_str(), L"independent") == 0 ||
            _wcsicmp(currentLayout.c_str(), L"per-monitor") == 0) {
            ok = WritePrivateProfileStringW(L"Wallpaper", L"Layout", L"span", config.c_str()) != FALSE && ok;
        }
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Scene", sceneText.c_str(), config.c_str()) != FALSE && ok;
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Image", imageText.c_str(), config.c_str()) != FALSE && ok;
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Video", videoText.c_str(), config.c_str()) != FALSE && ok;
        ok = WritePrivateProfileStringW(L"Wallpaper", L"ContentSource", contentText.c_str(), config.c_str()) != FALSE && ok;
        text::FlushProfileCache(config);
    }
    if (ok) {
        // Pure global mode and independent per-monitor mode are mutually exclusive:
        // switching to global clears stale per-monitor overrides cleanly.
        wallpaper::WallpaperMonitorAssignments assignments;
        if (assignments.Load()) assignments.ClearAll();
        wallpaper::NotifyWebWallpaperRuntimeWake();
    }
    return ok ? WallpaperServiceResult{true, L"壁纸选择已保存。"}
              : WallpaperServiceResult{false, L"无法保存当前壁纸状态。"};
}

std::wstring RuntimeSceneKey(const wallpaper::WallpaperLibraryItem& item) {
    if (item.kind != wallpaper::LibraryWallpaperKind::Scene) return {};
    const auto* definition = wallpaper::FindBuiltinWallpaper(item.id);
    return definition ? std::wstring(definition->runtimeKey) : std::wstring{};
}

bool IsContentId(std::wstring_view id) noexcept {
    return id.size() > content::WhaleContentPackageManager::kSourcePrefix.size() &&
           id.substr(0, content::WhaleContentPackageManager::kSourcePrefix.size()) ==
               content::WhaleContentPackageManager::kSourcePrefix;
}

fs::path CanonicalScenePackageRoot(const wallpaper::WallpaperLibraryItem& item) {
    if (IsContentId(item.id)) {
        content::ManagedContentPackageInfo package;
        std::wstring error;
        if (content::WhaleContentPackageManager::Resolve(
                content::ContentKind::Wallpaper, item.id, &package, &error)) {
            return package.packageRoot;
        }
        return {};
    }

    const fs::path& source = item.source;
    if (source.empty()) return {};
    std::error_code ec;
    const fs::path normalized = fs::absolute(source, ec).lexically_normal();
    if (ec) return {};
    if (fs::is_directory(normalized, ec) &&
        content::WhaleContentArchive::IsWallpaperExtension(normalized.extension().wstring()))
        return normalized;
    ec.clear();
    if (fs::is_regular_file(normalized, ec)) {
        fs::path current = normalized.parent_path();
        while (!current.empty()) {
            if (content::WhaleContentArchive::IsWallpaperExtension(current.extension().wstring())) return current;
            const fs::path parent = current.parent_path();
            if (parent == current) break;
            current = parent;
        }
    }
    return {};
}

WallpaperServiceResult ValidateCanonicalScene(const wallpaper::WallpaperLibraryItem& item) {
    const fs::path packageRoot = CanonicalScenePackageRoot(item);
    if (packageRoot.empty()) return {false, L"Scene 壁纸既不是内置场景，也不是有效的 .mdwall 内容包。"};

    content::LoadedWhaleContentPackage package;
    std::wstring error;
    if (!content::WhaleContentPackage::Load(packageRoot, &package, &error))
        return {false, error.empty() ? L"无法加载 .mdwall 内容包。" : error};

    content::ContentDefinition contentDefinition;
    if (!content::WhaleContentDefinitionLoader::FromPackage(package, &contentDefinition, &error))
        return {false, error.empty() ? L"ContentDefinition / ParameterSchema 无效。" : error};
    if (contentDefinition.kind != content::ContentKind::Wallpaper ||
        contentDefinition.runtime != content::ContentRuntimeKind::Scene)
        return {false, L".mdwall 内容包不是 Wallpaper Scene Runtime。"};

    content::SceneRuntimeDefinition sceneDefinition;
    if (!content::WhaleSceneSerializer::DeserializePackage(package, &sceneDefinition, &error))
        return {false, error.empty() ? L"Scene 内容定义无效。" : error};
    return {true, L"配置化 Scene 内容包已通过 ContentDefinition + Scene Runtime 校验。"};
}

WallpaperServiceResult ResolveCanonicalWebEntry(
    const wallpaper::WallpaperLibraryItem& item,
    fs::path* resolvedEntry) {
    content::ManagedContentPackageInfo managed;
    std::wstring error;
    if (!content::WhaleContentPackageManager::Resolve(
            content::ContentKind::Wallpaper, item.id, &managed, &error)) {
        return {false, error.empty() ? L"找不到已安装的 Web 内容包。" : error};
    }
    if (managed.runtime != content::ContentRuntimeKind::Web)
        return {false, L"内容包不是 Wallpaper Web Runtime。"};

    content::LoadedWhaleContentPackage package;
    if (!content::WhaleContentPackage::Load(managed.packageRoot, &package, &error))
        return {false, error.empty() ? L"无法加载 Web .mdwall 内容包。" : error};
    if (package.manifest.kind != content::ContentKind::Wallpaper ||
        package.manifest.runtime != content::ContentRuntimeKind::Web)
        return {false, L".mdwall 内容包不是 Wallpaper Web Runtime。"};

    fs::path entry;
    if (!content::WhaleContentPackage::ResolvePackagePath(
            package.root, package.manifest.entry, &entry, &error))
        return {false, error.empty() ? L"Web 内容包 entry 无效。" : error};

    std::error_code ec;
    if (!fs::is_regular_file(entry, ec))
        return {false, L"Web 内容包 entry 文件不存在。"};
    const auto extension = entry.extension().wstring();
    if (_wcsicmp(extension.c_str(), L".html") != 0 && _wcsicmp(extension.c_str(), L".htm") != 0)
        return {false, L"Web 内容包 entry 必须是 HTML 文件。"};
    if (resolvedEntry) *resolvedEntry = std::move(entry);
    return {true, L"配置化 Web 内容包已通过 Runtime + entry 校验。"};
}

WallpaperServiceResult ValidateCanonicalWeb(const wallpaper::WallpaperLibraryItem& item) {
    return ResolveCanonicalWebEntry(item, nullptr);
}

WallpaperServiceResult ValidateAssignableItem(const wallpaper::WallpaperLibraryItem& item) {
    if (item.id.empty()) return {false, L"壁纸库项目缺少 id。"};
    if (item.kind == wallpaper::LibraryWallpaperKind::Unknown)
        return {false, L"不支持的壁纸库项目类型。"};
    if (item.kind == wallpaper::LibraryWallpaperKind::Scene) {
        if (!RuntimeSceneKey(item).empty()) return {true, L"内置 Scene 可用于显示器分配。"};
        return ValidateCanonicalScene(item);
    }
    if (item.kind == wallpaper::LibraryWallpaperKind::Web) {
        if (IsContentId(item.id)) return ValidateCanonicalWeb(item);
        if (!wallpaper::WallpaperLibrary::IsTrustedWebUrl(item.source.wstring()))
            return {false, L"Web 壁纸必须是可信 HTTPS 地址。"};
    }
    if (item.kind == wallpaper::LibraryWallpaperKind::Image ||
        item.kind == wallpaper::LibraryWallpaperKind::Video) {
        std::error_code ec;
        const auto source = fs::absolute(item.source, ec).lexically_normal();
        if (ec || !fs::exists(source, ec) || !fs::is_regular_file(source, ec))
            return {false, item.kind == wallpaper::LibraryWallpaperKind::Image
                ? L"图片壁纸文件不存在。" : L"视频壁纸文件不存在。"};
    }
    return {true, L"壁纸库项目可用于显示器分配。"};
}

// Records the apply in the library's usage order.
//
// WallpaperEngine owns a WallpaperLibrary and calls MarkUsed on its own apply
// paths, but applies made through WallpaperService -- which is what the AI
// creator's "应用到桌面", the content manager and the per-monitor assignment
// go via -- never reached it. lastUsedUnixSeconds therefore stayed frozen at
// whatever the migration wrote for every wallpaper applied on those paths, so
// RecentlyUsed() ranks them by a timestamp that ignores most real usage.
//
// Bookkeeping only: a failure here must never fail an apply that already
// succeeded, so every path just logs and returns.
void MarkLibraryItemUsed(std::wstring_view id) {
    if (id.empty()) return;
    wallpaper::WallpaperLibrary library;
    std::wstring error;
    if (!library.Load(&error)) {
        whaledesk::log::Info(L"WallpaperService", L"壁纸使用时间未更新（无法加载库）: " + error);
        return;
    }
    if (!library.MarkUsed(id, &error)) {
        whaledesk::log::Info(L"WallpaperService", L"壁纸使用时间未更新: " + error);
    }
}

} // namespace

WallpaperServiceResult WallpaperService::GetState(WallpaperState* state) const {
    if (!state) return {false, L"WallpaperState 输出不能为空。"};
    const fs::path config = LocalWhaleDesKDirectory() / L"wallpaper.ini";
    text::ScopedProfileFileLock lock(config);
    const auto unicodeReady = EnsureWallpaperProfileUnicode(config);
    if (!unicodeReady.success) return unicodeReady;
    text::FlushProfileCache(config);

    WallpaperState next;
    next.enabled = GetPrivateProfileIntW(L"Wallpaper", L"Enabled", 1, config.c_str()) != 0;
    next.scene = ReadProfile(config, L"Scene", L"aurora");
    next.layout = ReadProfile(config, L"Layout", L"span");
    next.scale = ReadProfile(config, L"Scale", L"cover");
    next.fpsCap = GetPrivateProfileIntW(L"Wallpaper", L"FpsCap", 30, config.c_str());
    next.imageOrWebSource = ReadProfile(config, L"Image", L"");
    next.videoSource = ReadProfile(config, L"Video", L"");

    // Canonical Content Web selections persist their stable content:<id> in
    // addition to the last resolved HTML path. Re-resolve that ID on every
    // state load so package replacement may rename/move the manifest entry
    // without leaving the global runtime pinned to a stale physical path.
    if (_wcsicmp(next.scene.c_str(), L"web") == 0) {
        const std::wstring contentSource = ReadProfile(config, L"ContentSource", L"");
        if (IsContentId(contentSource)) {
            wallpaper::WallpaperLibraryItem item;
            item.id = contentSource;
            item.kind = wallpaper::LibraryWallpaperKind::Web;
            fs::path resolvedEntry;
            const auto resolved = ResolveCanonicalWebEntry(item, &resolvedEntry);
            if (resolved.success) {
                next.imageOrWebSource = std::move(resolvedEntry);
            } else {
                // A canonical Content Web selection must never fall back to
                // the last persisted physical HTML path. If the package is
                // missing, damaged, or its entry no longer validates, expose
                // the safe built-in scene for this state read instead.
                whaledesk::log::Warn(
                    L"WallpaperService",
                    L"Content Web 状态恢复失败，回退到 aurora: id=" + contentSource +
                        L", reason=" + resolved.message);
                next.scene = L"aurora";
                next.imageOrWebSource.clear();
                next.videoSource.clear();
            }
        }
    }

    *state = next;
    return {true, L"壁纸状态读取完成。"};
}

WallpaperServiceResult WallpaperService::SetEnabled(const bool enabled) const {
    const fs::path config = LocalWhaleDesKDirectory() / L"wallpaper.ini";
    text::ScopedProfileFileLock lock(config);
    const auto unicodeReady = EnsureWallpaperProfileUnicode(config);
    if (!unicodeReady.success) return unicodeReady;
    text::FlushProfileCache(config);

    const wchar_t* value = enabled ? L"1" : L"0";
    if (WritePrivateProfileStringW(L"Wallpaper", L"Enabled", value, config.c_str()) == FALSE) {
        whaledesk::log::Error(L"WallpaperService", L"SetEnabled(" + std::wstring(value) + L") 写入 ini 失败: " + config.wstring());
        return {false, L"无法保存壁纸启用状态。"};
    }
    text::FlushProfileCache(config);
    whaledesk::log::Info(L"WallpaperService", L"SetEnabled(" + std::wstring(value) + L") 成功保存至 " + config.wstring());
    return {true, enabled ? L"壁纸已启用，小组件不受影响。" : L"壁纸已停用，小组件仍可显示。"};
}

WallpaperServiceResult WallpaperService::ApplyWebPackage(const fs::path& package) const {
    whaledesk::log::Info(L"WallpaperService", L"ApplyWebPackage 请求: " + package.wstring());
    wallpaper::WallpaperPackageManifest manifest;
    std::wstring error;
    if (!wallpaper::WallpaperPackage::Validate(package, &manifest, &error)) {
        whaledesk::log::Error(L"WallpaperService", L"ApplyWebPackage 校验失败: " + error);
        return {false, error.empty() ? L".mdwall 校验失败。" : error};
    }
    if (manifest.type != wallpaper::WallpaperPackageType::Web) {
        whaledesk::log::Error(L"WallpaperService", L"ApplyWebPackage 类型不匹配: 不是 Web 类型");
        return {false, L"当前壁纸服务只接受 Web 类型 .mdwall。"};
    }

    std::error_code ec;
    const fs::path source = fs::absolute(package / manifest.entry, ec).lexically_normal();
    if (ec || !fs::exists(source, ec) || !fs::is_regular_file(source, ec)) {
        whaledesk::log::Error(L"WallpaperService", L"ApplyWebPackage entry 文件不存在: " + source.wstring());
        return {false, L".mdwall Web entry 不存在。"};
    }

    const auto persisted = PersistWallpaperSelection(L"web", source, {});
    if (!persisted.success) {
        whaledesk::log::Error(L"WallpaperService", L"ApplyWebPackage 保存配置失败: " + persisted.message);
        return persisted;
    }
    whaledesk::log::Info(L"WallpaperService", L"ApplyWebPackage 成功: \"" + manifest.title + L"\" -> " + source.wstring());
    return {true, L"已准备 Web 桌面：" + manifest.title + L" · " + source.wstring()};
}

WallpaperServiceResult WallpaperService::ApplyLibraryItem(const wallpaper::WallpaperLibraryItem& item) const {
    if (item.id.empty()) {
        whaledesk::log::Error(L"WallpaperService", L"ApplyLibraryItem 失败: 缺少 id");
        return {false, L"壁纸库项目缺少 id。"};
    }

    whaledesk::log::Info(L"WallpaperService", L"ApplyLibraryItem: id=" + item.id + L", title=\"" + item.title + L"\"");
    WallpaperServiceResult result{false, L"不支持的壁纸库项目类型。"};
    std::error_code ec;
    switch (item.kind) {
    case wallpaper::LibraryWallpaperKind::Scene: {
        const auto scene = RuntimeSceneKey(item);
        if (scene.empty()) {
            const auto canonical = ValidateCanonicalScene(item);
            if (!canonical.success) {
                whaledesk::log::Error(L"WallpaperService", L"配置化 Scene 校验失败: " + canonical.message);
                return canonical;
            }
            result = {false, L"该配置化 Scene 已进入内容框架；当前全局/跨屏入口仍只接受内置 Scene，请在目标显示器上分配该壁纸。"};
            break;
        }
        const auto persisted = PersistWallpaperSelection(scene, {}, {});
        if (persisted.success) whaledesk::log::Info(L"WallpaperService", L"已选择 Scene: " + scene);
        result = persisted.success ? WallpaperServiceResult{true, L"已选择 Scene：" + item.title} : persisted;
        break;
    }
    case wallpaper::LibraryWallpaperKind::Image: {
        const fs::path source = fs::absolute(item.source, ec).lexically_normal();
        if (ec || !fs::exists(source, ec) || !fs::is_regular_file(source, ec)) {
            whaledesk::log::Error(L"WallpaperService", L"图片壁纸文件不存在: " + source.wstring());
            result = {false, L"图片壁纸文件不存在。"};
            break;
        }
        const auto persisted = PersistWallpaperSelection(L"image", source, {});
        if (persisted.success) whaledesk::log::Info(L"WallpaperService", L"已选择图片壁纸: " + source.wstring());
        result = persisted.success ? WallpaperServiceResult{true, L"已选择图片壁纸：" + item.title} : persisted;
        break;
    }
    case wallpaper::LibraryWallpaperKind::Video: {
        const fs::path source = fs::absolute(item.source, ec).lexically_normal();
        if (ec || !fs::exists(source, ec) || !fs::is_regular_file(source, ec)) {
            whaledesk::log::Error(L"WallpaperService", L"视频壁纸文件不存在: " + source.wstring());
            result = {false, L"视频壁纸文件不存在。"};
            break;
        }
        const auto persisted = PersistWallpaperSelection(L"video", {}, source);
        if (persisted.success) whaledesk::log::Info(L"WallpaperService", L"已选择视频壁纸: " + source.wstring());
        result = persisted.success ? WallpaperServiceResult{true, L"已选择视频壁纸：" + item.title} : persisted;
        break;
    }
    case wallpaper::LibraryWallpaperKind::Web: {
        if (!IsContentId(item.id)) {
            result = {false, L"Web 库项目必须通过已验证的 .mdwall 包路径应用。"};
            break;
        }
        fs::path source;
        const auto valid = ResolveCanonicalWebEntry(item, &source);
        if (!valid.success) {
            whaledesk::log::Error(L"WallpaperService", L"配置化 Web 校验失败: " + valid.message);
            result = valid;
            break;
        }
        const auto persisted = PersistWallpaperSelection(L"web", source, {}, item.id);
        if (persisted.success)
            whaledesk::log::Info(L"WallpaperService", L"已选择 Content Web 壁纸: " + source.wstring());
        result = persisted.success ? WallpaperServiceResult{true, L"已选择 Web 壁纸：" + item.title} : persisted;
        break;
    }
    case wallpaper::LibraryWallpaperKind::Unknown:
        break;
    }
    if (result.success) MarkLibraryItemUsed(item.id);
    return result;
}

WallpaperServiceResult WallpaperService::AssignLibraryItemToMonitor(
    const wallpaper::WallpaperLibraryItem& item,
    std::wstring_view monitorId,
    std::wstring_view friendlyName) const {
    if (monitorId.empty()) return {false, L"显示器 id 不能为空。"};
    const auto valid = ValidateAssignableItem(item);
    if (!valid.success) return valid;

    wallpaper::WallpaperMonitorAssignments assignments;
    std::wstring error;
    if (!assignments.Load(&error))
        return {false, error.empty() ? L"无法读取显示器壁纸分配。" : error};

    const fs::path config = LocalWhaleDesKDirectory() / L"wallpaper.ini";
    text::ScopedProfileFileLock lock(config);
    const auto unicodeReady = EnsureWallpaperProfileUnicode(config);
    if (!unicodeReady.success) return unicodeReady;
    text::FlushProfileCache(config);

    // When entering per-monitor mode from global (or with an unassigned sibling),
    // seed other displays with the active global wallpaper so picking one monitor
    // keeps every display populated and independent.
    const std::wstring currentLayout = ReadProfile(config, L"Layout", L"span");
    if (_wcsicmp(currentLayout.c_str(), L"independent") != 0 || assignments.Items().empty()) {
        if (!wallpaper::SeedUnassignedMonitorsFromConfig(assignments, config, &error))
            return {false, error.empty() ? L"无法初始化其他显示器默认壁纸。" : error};
    }

    if (!assignments.AssignById(std::wstring(monitorId), item.id, std::wstring(friendlyName), &error))
        return {false, error.empty() ? L"无法保存显示器壁纸分配。" : error};

    bool layoutSaved = WritePrivateProfileStringW(L"Wallpaper", L"Enabled", L"1", config.c_str()) != FALSE;
    layoutSaved = (WritePrivateProfileStringW(L"Wallpaper", L"Layout", L"independent", config.c_str()) != FALSE) && layoutSaved;
    text::FlushProfileCache(config);
    if (!layoutSaved) return {false, L"无法切换到每屏独立布局。"};

    wallpaper::NotifyWebWallpaperRuntimeWake();
    // Putting a wallpaper on a monitor is a use of it, same as a global apply.
    MarkLibraryItemUsed(item.id);
    return {true, L"已将壁纸分配到显示器：" + item.title};
}

bool WallpaperService::NeedsPerMonitorApply(const wallpaper::WallpaperLibraryItem& item) const {
    // A Content Scene is the only valid-library item the global entry cannot carry. It is
    // not "unsupported" in general: the per-monitor assignment path resolves content:<id>
    // through the same content resolver, so the item is applicable, just not globally.
    if (item.kind != wallpaper::LibraryWallpaperKind::Scene) return false;
    if (!IsContentId(item.id)) return false;
    return RuntimeSceneKey(item).empty();
}

WallpaperServiceResult WallpaperService::ClearMonitorAssignment(std::wstring_view monitorId) const {    if (monitorId.empty()) return {false, L"显示器 id 不能为空。"};
    wallpaper::WallpaperMonitorAssignments assignments;
    std::wstring error;
    if (!assignments.Load(&error))
        return {false, error.empty() ? L"无法读取显示器壁纸分配。" : error};
    if (!assignments.Clear(monitorId, &error))
        return {false, error.empty() ? L"无法清除显示器壁纸分配。" : error};
    return {true, L"显示器壁纸分配已清除。"};
}

} // namespace whaledesk::desktop
