; WhaleDesK Windows installer
; Build:
;   makensis /DSTAGE_DIR="C:\pkg\WhaleDesK\x64" /DOUTPUT_FILE="WhaleDesK-x64-Setup.exe" packaging\windows\installer.nsi
;
; STAGE_DIR must be the canonical tree produced by packaging\windows\stage.ps1 -Architecture x64.

Unicode true

!include "MUI2.nsh"

!ifndef STAGE_DIR
    !error "STAGE_DIR is required."
!endif
!ifndef OUTPUT_FILE
    !define OUTPUT_FILE "WhaleDesK-x64-Setup.exe"
!endif

!define PRODUCT_NAME "WhaleDesK"
!ifndef PRODUCT_VERSION
    !define PRODUCT_VERSION "0.1.3"
!endif
!define PRODUCT_PUBLISHER "GoodLoongStudio"
!define PRODUCT_REG_KEY "Software\GoodLoongStudio\WhaleDesK"
!define UNINSTALL_REG_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\WhaleDesK"

; Microsoft Partner Center reads the package version from the installer's Windows
; version resource. Without VIProductVersion the EXE reports version 0.0.0.0 and the
; Store submission cannot be versioned. VIProductVersion requires four components.
!define PRODUCT_VERSION_QUAD "${PRODUCT_VERSION}.0"

Name "${PRODUCT_NAME}"
OutFile "${OUTPUT_FILE}"

VIProductVersion "${PRODUCT_VERSION_QUAD}"
VIFileVersion "${PRODUCT_VERSION_QUAD}"
VIAddVersionKey "ProductName" "${PRODUCT_NAME}"
VIAddVersionKey "ProductVersion" "${PRODUCT_VERSION}"
VIAddVersionKey "FileVersion" "${PRODUCT_VERSION}"
VIAddVersionKey "CompanyName" "${PRODUCT_PUBLISHER}"
VIAddVersionKey "FileDescription" "${PRODUCT_NAME} ${PRODUCT_VERSION} Installer"
VIAddVersionKey "LegalCopyright" "Copyright (c) GoodLoongStudio"
InstallDir "$PROGRAMFILES64\WhaleDesK"

; File search depends on gozd, which must run as an elevated Windows service to
; read the NTFS index. A per-user/unelevated installation silently skipped that
; service and left WhaleDesK's file-search UI permanently unavailable.
RequestExecutionLevel admin
SetCompressor /SOLID lzma
ShowInstDetails show
ShowUninstDetails show

Var InstallMode

!insertmacro MUI_PAGE_WELCOME
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE CheckInstallDirectoryLength
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH
!insertmacro MUI_LANGUAGE "SimpChinese"

Function .onInit
    SetRegView 64
    StrCpy $InstallMode "all"
    SetShellVarContext all
FunctionEnd

Function CheckInstallDirectoryLength
    StrLen $0 "$INSTDIR"
    IntCmp $0 85 Done Done Warn
Warn:
    MessageBox MB_OK|MB_ICONEXCLAMATION \
        "当前安装路径长度为 $0 个字符。建议使用较短路径，例如 C:\Program Files\WhaleDesK 或 D:\Apps\WhaleDesK。安装不会被阻止。"
Done:
FunctionEnd

Section "WhaleDesK"
    ; An in-place upgrade must not leave the previous desktop runtime and its
    ; Widget helpers alive. Otherwise the new UI talks to old in-memory code
    ; even though the files on disk were replaced.
    nsExec::ExecToLog '"$SYSDIR\taskkill.exe" /F /T /IM WhaleDesK.exe'
    Pop $0
    nsExec::ExecToLog '"$SYSDIR\taskkill.exe" /F /T /IM WhaleDesKWallpaper.exe'
    Pop $0
    nsExec::ExecToLog '"$SYSDIR\taskkill.exe" /F /T /IM WhaleDesKHarness.exe'
    Pop $0

    ; A previous WhaleDesK release may own either the legacy goz service or
    ; whaledesk-index. Stop both before replacing executables.
    IfFileExists "$INSTDIR\Goz\gozd.exe" 0 LegacyGozUpgradeStopped
    nsExec::Exec '"$INSTDIR\Goz\gozd.exe" uninstall'
    Pop $0
LegacyGozUpgradeStopped:
    IfFileExists "$INSTDIR\Index\WhaleDesKIndexd.exe" 0 IndexUpgradeStopped
    nsExec::Exec '"$INSTDIR\Index\WhaleDesKIndexd.exe" uninstall'
    Pop $0
IndexUpgradeStopped:
    Sleep 500
    RMDir /r "$INSTDIR\Goz"
    RMDir /r "$INSTDIR\Wallpapers"
    RMDir /r "$INSTDIR\AI"
    RMDir /r "$INSTDIR\UI"
    Delete "$INSTDIR\.fastdev-state.json"
    Delete "$INSTDIR\WhaleDesKHarness.exe"

    SetOutPath "$INSTDIR"
    File /r "${STAGE_DIR}\*.*"
    WriteUninstaller "$INSTDIR\Uninstall.exe"

    ; File search is client/server: WhaleDesKIndex.exe queries the elevated
    ; whaledesk-index daemon. Install the service and wait until the pipe/index
    ; reports ready.
    nsExec::ExecToLog '"$INSTDIR\Index\WhaleDesKIndexd.exe" install'
    Pop $0
    StrCmp $0 "0" IndexServiceInstalled
    SetErrorLevel 5
    Abort "无法安装文件搜索索引服务（WhaleDesKIndexd 返回 $0）。"

IndexServiceInstalled:
    DetailPrint "正在启动并等待文件索引服务（whaledesk-index）就绪..."
    StrCpy $1 0
IndexServiceReadyCheck:
    nsExec::Exec '"$INSTDIR\Index\WhaleDesKIndex.exe" --status'
    Pop $0
    StrCmp $0 "0" IndexServiceReady
    IntOp $1 $1 + 1
    IntCmp $1 60 IndexServiceTimeout IndexServiceRetry IndexServiceTimeout

IndexServiceRetry:
    Sleep 1000
    Goto IndexServiceReadyCheck

IndexServiceTimeout:
    SetErrorLevel 5
    Abort "文件搜索索引服务启动超时。请重新运行安装程序；如果问题持续，请检查 Windows 服务 whaledesk-index。"

IndexServiceReady:
    DetailPrint "文件索引服务（whaledesk-index）已就绪。"

    ; Recreate shortcut files instead of updating them in place. Explorer may
    ; otherwise keep the previous shortcut/icon metadata when an application is
    ; reinstalled to the same path with the same icon filename.
    Delete "$SMPROGRAMS\WhaleDesK.lnk"
    Delete "$DESKTOP\WhaleDesK.lnk"
    CreateShortCut "$SMPROGRAMS\WhaleDesK.lnk" "$INSTDIR\WhaleDesK.exe" "" "$INSTDIR\Assets\WhaleWhale.ico" 0
    CreateShortCut "$DESKTOP\WhaleDesK.lnk" "$INSTDIR\WhaleDesK.exe" "" "$INSTDIR\Assets\WhaleWhale.ico" 0

    ; Tell Explorer that shell/icon metadata changed so an in-place upgrade does
    ; not keep rendering a cached icon from the previous WhaleDesK installation.
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'

    WriteRegStr HKLM "${PRODUCT_REG_KEY}" "InstallDir" "$INSTDIR"
    WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "DisplayName" "${PRODUCT_NAME}"
    WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
    WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
    WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "DisplayIcon" "$INSTDIR\WhaleDesK.exe"
    WriteRegStr HKLM "${UNINSTALL_REG_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegDWORD HKLM "${UNINSTALL_REG_KEY}" "NoModify" 1
    WriteRegDWORD HKLM "${UNINSTALL_REG_KEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
    SetRegView 64
    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "WhaleDesK"
    ReadRegStr $0 HKLM "${PRODUCT_REG_KEY}" "InstallDir"
    StrCmp $0 "$INSTDIR" 0 PerUserUninstall
    StrCpy $InstallMode "all"
    SetShellVarContext all
    DeleteRegKey HKLM "${UNINSTALL_REG_KEY}"
    DeleteRegKey HKLM "${PRODUCT_REG_KEY}"
    Goto RemoveFiles

; Legacy cleanup for older per-user installations that existed before file
; search became a required service-backed feature.
PerUserUninstall:
    StrCpy $InstallMode "current"
    SetShellVarContext current
    DeleteRegKey HKCU "${UNINSTALL_REG_KEY}"
    DeleteRegKey HKCU "${PRODUCT_REG_KEY}"

RemoveFiles:
    ; Stop any running product processes before removing binaries so files are
    ; never locked in place during uninstall.
    nsExec::ExecToLog '"$SYSDIR\taskkill.exe" /F /T /IM WhaleDesK.exe'
    Pop $0
    nsExec::ExecToLog '"$SYSDIR\taskkill.exe" /F /T /IM WhaleDesKWallpaper.exe'
    Pop $0
    nsExec::ExecToLog '"$SYSDIR\taskkill.exe" /F /T /IM WhaleDesKHarness.exe'
    Pop $0
    Sleep 500

    ; Stop and unregister the indexer before deleting its executable. This is
    ; also required for upgrades because Windows locks a running service image.
    StrCmp $InstallMode "all" 0 IndexServiceRemoved
    IfFileExists "$INSTDIR\Index\WhaleDesKIndexd.exe" 0 CheckLegacyGozUninstall
    nsExec::Exec '"$INSTDIR\Index\WhaleDesKIndexd.exe" uninstall'
    Pop $0
CheckLegacyGozUninstall:
    IfFileExists "$INSTDIR\Goz\gozd.exe" 0 IndexServiceRemoved
    nsExec::Exec '"$INSTDIR\Goz\gozd.exe" uninstall'
    Pop $0
IndexServiceRemoved:
    Delete "$SMPROGRAMS\WhaleDesK.lnk"
    Delete "$DESKTOP\WhaleDesK.lnk"
    Delete "$INSTDIR\WhaleDesK.exe"
    Delete "$INSTDIR\WhaleDesKWallpaper.exe"
    Delete "$INSTDIR\WhaleDesKHarness.exe"
    Delete "$INSTDIR\LICENSE"
    Delete "$INSTDIR\THIRD-PARTY-NOTICES.md"
    Delete "$INSTDIR\.fastdev-state.json"
    Delete "$INSTDIR\Uninstall.exe"

    ; Delete only product-owned subtrees. Never recursively delete an arbitrary
    ; user-selected install root.
    RMDir /r "$INSTDIR\Runtime"
    RMDir /r "$INSTDIR\AI"
    RMDir /r "$INSTDIR\Pi"
    RMDir /r "$INSTDIR\Goz"
    RMDir /r "$INSTDIR\Index"
    RMDir /r "$INSTDIR\Assets"
    RMDir /r "$INSTDIR\UI"
    RMDir /r "$INSTDIR\Config"
    RMDir /r "$INSTDIR\Wallpapers"
    RMDir /r "$INSTDIR\Widgets"
    ; Content-creation skills ship next to the executable (content_skill_get reads
    ; <install>/skills/<name>/SKILL.md). Forgetting this line leaves the whole
    ; skill set behind after uninstall.
    RMDir /r "$INSTDIR\skills"
    RMDir "$INSTDIR"
SectionEnd
