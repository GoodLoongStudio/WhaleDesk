# 隐私政策 / Privacy Policy — WhaleDesK（鲸鱼桌面）

最后更新 / Last updated: 2027-01-02  
发布方 / Publisher: GoodLoongStudio

---

## 简体中文

### 1. 概述
WhaleDesK（鲸鱼桌面）是一款本地优先的 Windows 桌面美化与效率工具。**我们不运营自建云端服务器，不收集遥测数据，不包含任何广告、分析统计或用户行为追踪 SDK。**

### 2. 本地存储的数据
以下数据仅保存在你的本机设备中，不会上传给 GoodLoongStudio：
- 壁纸、桌面小组件布局与外观设置（`%LOCALAPPDATA%\WhaleDesK\`）。
- AI 对话历史与本地记忆（仅在你使用 AI 对话功能时创建，存放于 `%LOCALAPPDATA%\WhaleDesK\Conversation\` 与 `Memory\`）。
- 你配置的 AI 服务 API 密钥（使用 **Windows 凭据管理器**加密存储；不会写入明文日志或上报给开发者）。
- 运行日志与崩溃转储（仅保存在 `%LOCALAPPDATA%\WhaleDesK\Logs\` 与 `Crashes\`，自动轮转并脱敏常见密钥格式，仅在你主动查看或分享诊断时离开你的设备）。

### 3. 第三方 AI 服务（BYOK）
WhaleDesK 采用用户自带密钥（Bring Your Own Key）模式：当你主动配置并使用第三方或本地 OpenAI 兼容模型接口时，你的对话输入和必要上下文会**直接从你的设备发送至你自行配置的服务端点**，不受 GoodLoongStudio 经手或存储。相关数据处理遵循该服务商自身的隐私政策。

### 4. 网络访问与本地文件搜索
- 应用/文件搜索完全在本机执行（优先使用已安装的本地索引服务，否则仅扫描你的桌面/文档/下载/图片/视频/音乐及用户目录顶层），不会将文件名或内容上传至外部网络。
- 仅当你主动添加 HTTPS 网页壁纸或使用 AI 接口时，软件才会发起对应的网络连接。

### 5. 权限说明
- 微软商店（MSIX）版本仅申请 `runFullTrust` 桌面应用运行能力，不申请 `packagedServices` 或 `localSystemServices` 系统服务权限。
- 卸载应用或删除 `%LOCALAPPDATA%\WhaleDesK\` 即可清除本机全部数据。

### 6. 联系与更新
如有隐私相关问题，请通过 GoodLoongStudio 官方仓库 Issue 反馈：  
`https://github.com/GoodLoongStudio/WhaleDesk/issues`

---

## English

### 1. Overview
WhaleDesK is a local-first Windows desktop customization and productivity application. **GoodLoongStudio does not operate cloud tracking servers, does not collect telemetry or analytics, and does not include advertising SDKs.**

### 2. Data Stored Locally
All application data stays solely on your Windows device and is never uploaded to GoodLoongStudio:
- Wallpaper, widget layout, and appearance preferences (`%LOCALAPPDATA%\WhaleDesK\`).
- AI chat history and local memory created when you use the assistant (`%LOCALAPPDATA%\WhaleDesK\Conversation\` and `Memory\`).
- API keys you configure, stored encrypted in **Windows Credential Manager** (never written in plaintext logs or transmitted to GoodLoongStudio).
- Diagnostic logs and crash minidumps (`%LOCALAPPDATA%\WhaleDesK\Logs\` and `Crashes\`), automatically rotated with secret redaction, leaving your device only if you choose to export or share them.

### 3. Third-Party AI Endpoints (BYOK)
WhaleDesK operates on a Bring-Your-Own-Key model. When you configure and send messages to a local or third-party OpenAI-compatible AI endpoint, your prompts are sent **directly from your device to the endpoint you configured**. GoodLoongStudio does not proxy, inspect, or retain those requests. Your chosen provider's privacy policy governs that traffic.

### 4. File Search and Network Access
- App and file search run entirely locally (using an optional installed local indexer or a bounded user-space scan of Desktop, Documents, Downloads, Pictures, Videos, Music, and the top level of your user profile). File names and contents are never uploaded.
- Network access occurs only when you load an HTTPS web wallpaper or invoke an AI endpoint you configured.

### 5. Capabilities and Data Deletion
- The Microsoft Store (MSIX) package requests only `runFullTrust` and does not declare `packagedServices` or `localSystemServices`.
- You can remove all local data at any time by uninstalling the app and deleting `%LOCALAPPDATA%\WhaleDesK\`.

### 6. Contact
For privacy questions, please open an issue at:  
`https://github.com/GoodLoongStudio/WhaleDesk/issues`
