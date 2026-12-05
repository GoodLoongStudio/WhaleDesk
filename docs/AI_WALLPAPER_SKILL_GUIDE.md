# WhaleDesK AI 壁纸与组件创作 Skill 使用指引

把下面任意一种方式发给你常用的强 Agent（Claude Code、Codex、Cursor、Antigravity、Cindy 等），它就能直接按 WhaleDesK 运行态全量能力（多精灵分层、4 种混合模式、遮罩、2.5D 深度视差/水流/波纹/摇曳、2D Puppet 形变与弹簧物理、序列帧与力场粒子、13 项后处理、视频图层、3D 网格/12 盏灯/雾、数据小组件以及 WE 兼容 Web 壁纸）产出立即可用的内容包。

## 方式一：零安装，直接复制网页链接给任意 Agent（最快）

直接把下面这段话复制粘贴给 Agent：

```text
请先阅读 WhaleDesK 官方创作规范：
https://raw.githubusercontent.com/GoodLoongStudio/WhaleDesk/main/skills/whaledesk-creator/SKILL.md
（按需参考同目录下的 references/、templates/ 与 scripts/validate_package.py）

然后帮我制作一个 WhaleDesK 动态壁纸（.wdwall）：
主题：【在这里写你的创意，例如：赛博朋克雨夜 2.5D 视差 + 音频响应霓虹雨滴】
要求：生成完整素材与配置文件，先运行 validate_package.py 自检并用 pack_package.py 打包成单文件 .wdwall；如果本机装了 WhaleDesK，再做真实渲染预览供我确认。
```

## 方式二：一条命令安装为常驻 Agent Skill

适用于支持 Agent Skills 开放标准的客户端（Claude Code / Codex / Cursor / Antigravity 等）：

```bash
npx skills add GoodLoongStudio/WhaleDesk --skill whaledesk-creator
```

或者直接将安装目录中的 `skills/whaledesk-creator/`（仓库路径对应 `skills/whaledesk-creator`）导入你的 Agent Skill 目录。装好后无需再贴链接，直接说：

- *“用 whaledesk-creator 帮我做一个 2.5D 视差森林萤火虫动态壁纸”*
- *“用 whaledesk-creator 做一个极简玻璃时钟+当前播放音乐桌面小组件”*
- *“用 whaledesk-creator 做一个支持音频响应和参数调色的 WebGL 极光 Web 壁纸”*

## 方式三：Windows 本机真引擎闭环校验与视觉预览（可选增强）

如果 Agent 运行在已安装 WhaleDesK 的 Windows 电脑上，除了跨平台静态预检与打包（`validate_package.py` / `pack_package.py`）外，还支持直接调用真实引擎校验、离屏渲染 PNG 给多模态模型自查，并一键应用（支持单文件 `.wdwall`/`.wdwidget` ZIP 压缩包与源码目录）：

```powershell
# 1. 真引擎解析 + 校验 + 路由检查（输出 JSON）
WhaleDesK.exe --validate-package "C:\path\to\MyTheme.wdwall"

# 2. 真 D3D11 / D2D 离屏渲染多帧 PNG，供 Agent 视觉自审
WhaleDesK.exe --render-preview "C:\path\to\MyTheme.wdwall" --out "C:\temp\preview" --times 0,0.4,1.2 --width 640 --height 360

# 3. 确认满意后安装并一键应用到桌面（支持拖放、文件导入或命令行）
WhaleDesK.exe --set-wallpaper "C:\path\to\MyTheme.wdwall"
```
