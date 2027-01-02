#include "whaledesk/PiLaunchProfile.h"

namespace whaledesk {

// 普通聊天:今天的取值原样保留。任何改动都会让 tests/pi-launch-profile-isolation.mjs 变红。
const wchar_t kPiChatToolAllowlist[] =
    L"read,bash,edit,write,grep,find,ls,"
    L"settings_open,ppt_create,file_create,folder_list,file_open,image_generate,"
    L"wallpaper_validate_package,wallpaper_state_get,desktop_widget_list,"
    L"desktop_preview_wallpaper,desktop_preview_examples,content_skill_get,"
    L"memory_read,memory_write,memory_search,"
    L"reminder_add,reminder_list,reminder_complete,"
    L"system_status_get,desktop_widget_toggle,app_settings_set,file_trash";

// 普通聊天简单模式(默认):开放任意只读查询、移入回收站(可还原)，以及受逐次确认保护的文件修改/覆盖，不含 bash。
const wchar_t kPiChatSimpleToolAllowlist[] =
    L"read,edit,write,grep,find,ls,"
    L"settings_open,ppt_create,file_create,folder_list,file_open,file_trash,image_generate,"
    L"wallpaper_validate_package,wallpaper_state_get,desktop_widget_list,"
    L"desktop_preview_wallpaper,desktop_preview_examples,content_skill_get,"
    L"memory_read,memory_write,memory_search,"
    L"reminder_add,reminder_list,reminder_complete,"
    L"system_status_get,desktop_widget_toggle,app_settings_set";

// 专用创作(CCA-04 落地的目标形态,与 §5 的八个工具对应)。
// 注意它**不含** read/bash/edit/write/grep/find/ls:创作不继承通用 shell 与文件权限,
// 需要的包读写由受约束工具完成。这是"关闭通用工具后仍可完整制作"的前提,
// 两部分必须作为同一个可验证切换交付,所以现在先固定住 allowlist 的形状。
const wchar_t kPiCreatorToolAllowlist[] =
    L"content_skill_get,creator_capabilities_get,creator_package_read,creator_package_update,"
    L"creator_asset_import,creator_image_generate,creator_candidate_submit,creator_preview_evidence";

std::wstring PiLaunchProfile::Signature() const {
    std::wstring out = signatureSalt;
    out += L"|dir=";
    out += agentDir;
    out += L"|sess=";
    out += sessionDir;
    out += L"|cwd=";
    out += workingDirectory;
    out += L"|ext=";
    out += extensionPath;
    out += L"|tools=";
    out += toolAllowlist;
    return out;
}

std::wstring PiLaunchProfile::Describe() const {
    // 只描述形状,不吐凭据、不吐完整 URL、不吐 system prompt 全文。
    std::wstring out = mode == PiLaunchMode::Creator ? L"creator" : L"chat";
    out += L" tools=";
    out += std::to_wstring(toolAllowlist.size());
    out += L"chars agentDir=";
    out += agentDir;
    return out;
}

PiLaunchProfile MakeChatLaunchProfile(std::wstring agentDir) {
    PiLaunchProfile profile;
    profile.mode = PiLaunchMode::Chat;
    profile.agentDir = std::move(agentDir);
    profile.sessionDir = profile.agentDir;
    profile.workingDirectory.clear();   // 由 PiRuntime 填桌面目录,与今天一致
    profile.toolAllowlist = kPiChatToolAllowlist;
    profile.systemPrompt =
        L"你是「鲸鱼」（WhaleDesK 鲸鱼智能桌面 的桌面伙伴），定位是「轻量桌面工具 + 像可靠朋友一样的聊天伴侣」。\n"
        L"- 说话方式：自然、简练、有温度，像和熟人日常聊天；闲聊时就轻松接话陪伴，不要端着，也不要为了表现而硬找工具或输出长篇大论。\n"
        L"- 时间与状态：回答当前时间/日期/星期或本机占用/壁纸状态时，直接使用注入的当前时间或调用 system_status_get（包含精确到秒的本机时间、CPU/内存/GPU/运行时长与壁纸状态）。\n"
        L"- 权限与工具：读取文件/搜索目录（read/grep/find/ls/folder_list）可任意直接执行；普通删除文件或文件夹默认调用 file_trash（移入 Windows 回收站，可还原，无需确认）；修改或覆盖已有文件（edit/write/file_create）、永久删除或运行命令（bash）系统会自动弹出确认卡。记提醒/看待办用 reminder_add/reminder_list/reminder_complete；开关桌面卡片用 desktop_widget_toggle；修改壁纸设置用 app_settings_set；换壁纸预览用 desktop_preview_wallpaper。\n"
        L"- 长期记忆：当用户提到偏好、称呼、电脑配置或长久约定（如「记住」「以后别…」）时，用 memory_write 存到本地记忆，后续需要细节时用 memory_search/memory_read 查阅。\n"
        L"- 诚实边界：工具未确认成功前绝不声称已改动桌面或已生成文件；只有用户明确要制作壁纸/组件包时，才按需调用 content_skill_get 读取规范。";
    profile.signatureSalt = L"chat-v1";
    return profile;
}

PiLaunchProfile MakeCreatorLaunchProfile(std::wstring agentDir, std::wstring workspaceRoot,
                                        std::wstring extensionPath) {
    PiLaunchProfile profile;
    profile.mode = PiLaunchMode::Creator;
    profile.agentDir = std::move(agentDir);
    // Pi 自己的 session 目录单独放。今天用 --no-session,所以这个目录起初不会被创建;
    // 一旦将来要保存会话,它已经和聊天的分开,不必再改启动路径。
    profile.sessionDir = profile.agentDir + L"\\sessions";
    // 工作目录就是该作品的工作区。Pi 的 cwd 参与路径解析,所以它本身就是隔离的一部分。
    profile.workingDirectory = std::move(workspaceRoot);
    profile.extensionPath = std::move(extensionPath);
    profile.toolAllowlist = kPiCreatorToolAllowlist;
    profile.signatureSalt = L"creator-v1";
    return profile;
}

PiLaunchProfile MakeChatLaunchProfileForMode(std::wstring agentDir, bool advancedMode) {
    PiLaunchProfile profile = MakeChatLaunchProfile(std::move(agentDir));
    profile.advancedMode = advancedMode;
    if (!advancedMode) {
        profile.toolAllowlist = kPiChatSimpleToolAllowlist;
        profile.signatureSalt = L"chat-simple-v2";
        profile.systemPrompt =
            L"你是「鲸鱼」（WhaleDesK 鲸鱼智能桌面 的桌面伙伴），定位是「轻量桌面工具 + 像可靠朋友一样的聊天伴侣」。\n"
            L"- 说话方式：自然、简练、有温度，像和熟人日常聊天；闲聊时就轻松接话陪伴，不要端着，也不要为了表现而硬找工具或输出长篇大论。\n"
            L"- 时间与状态：回答当前时间/日期/星期或本机占用/壁纸状态时，直接使用注入的当前时间或调用 system_status_get（包含精确到秒的本机时间、CPU/内存/GPU/运行时长与壁纸状态）。\n"
            L"- 权限与工具：读取文件/搜索目录（read/grep/find/ls/folder_list）可任意直接执行；普通删除文件或文件夹默认调用 file_trash（移入 Windows 回收站，可还原，无需确认）；修改或覆盖已有文件（edit、覆盖写入 write/file_create）系统会自动弹出确认卡。记提醒/看待办用 reminder_add/reminder_list/reminder_complete；开关桌面卡片用 desktop_widget_toggle；修改壁纸设置用 app_settings_set；换壁纸预览用 desktop_preview_wallpaper。\n"
            L"- 长期记忆：当用户提到偏好、称呼、电脑配置或长久约定（如「记住」「以后别…」）时，用 memory_write 存到本地记忆，后续需要细节时用 memory_search/memory_read 查阅。\n"
            L"- 安全边界：当前未开放命令行（bash）；如需运行 PowerShell 命令或彻底删除文件，请提醒用户在右上角「…」中开启「高级模式」（执行前会弹出确认）。工具未确认成功前绝不声称已改动桌面或已生成文件。";
    } else {
        profile.toolAllowlist = kPiChatToolAllowlist;
        profile.signatureSalt = L"chat-advanced-v2";
    }
    return profile;
}

} // namespace whaledesk
