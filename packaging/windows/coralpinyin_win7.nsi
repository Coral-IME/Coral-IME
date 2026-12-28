Unicode true
RequestExecutionLevel admin
ManifestSupportedOS all
; 整体压缩词库、模型和各程序的重复内容。安装时直接解包原始文件。
SetCompressor /SOLID lzma
SetCompressorDictSize 32
AllowSkipFiles off
!include "MUI2.nsh"
!include "x64.nsh"
!include "${__FILEDIR__}\product_identity.nsh"
!define APP "${CORAL_ID_APP_REGISTRY}"
!define LAUNCH "${CORAL_ID_LAUNCHER_REGISTRY}"
!define PATHVALUE "${CORAL_ID_INSTALL_PATH_VALUE}"
!define UNKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\coralpinyin"
!define CLS "Software\Classes\CLSID\{81A20B05-7035-4929-9181-DF030E5455B9}"
!define SVCKEY "SYSTEM\CurrentControlSet\Services\${CORAL_ID_SERVICE_NAME}"
!define R32 "$WINDIR\SysWOW64\regsvr32.exe"
!define R64 "$WINDIR\Sysnative\regsvr32.exe"
!define DLL32 "$INSTDIR\${CORAL_ID_TSF_X86_DLL}"
!define DLL64 "$INSTDIR\${CORAL_ID_TSF_X64_DLL}"
!define HELPER "$INSTDIR\coral_win7_setup.exe"
!define SHORTCUT "$SMPROGRAMS\珊瑚输入法 (Win7).lnk"
Name "珊瑚输入法 Win7 ${EDITION} ${PRODUCT_VERSION}"
OutFile "${OUTPUT_FILE}"
Icon "${PAYLOAD}\res\pinyin.ico"
ShowInstDetails show
ShowUninstDetails show
!insertmacro MUI_PAGE_LICENSE "${PAYLOAD}\legal\安装前须知.txt"
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "SimpChinese"

Var mutex
Var machineMutex
Var phase
Var filesOwned
Var keysOwned
Var attempted32
Var attempted64
Var result

!macro StopWith code message
    MessageBox MB_ICONSTOP|MB_OK "${message}" /SD IDOK
    SetErrorLevel ${code}
    Quit
!macroend

!macro Guard
    ${IfNot} ${RunningX64}
        !insertmacro StopWith 1150 "此包仅支持 Windows 7 SP1 x64。"
    ${EndIf}
    InitPluginsDir
    File "/oname=$PLUGINSDIR\platform.exe" "${PAYLOAD}\coral_win7_setup.exe"
    ClearErrors
    ExecWait '"$PLUGINSDIR\platform.exe" --platform' $result
    ${If} ${Errors}
    ${OrIf} $result != 0
        !insertmacro StopWith 1150 "仅支持 Windows 7 SP1 x64，未修改安装。"
    ${EndIf}
    ; 固定受保护目录，忽略命令行提供的安装及卸载路径。
    StrCpy $INSTDIR "$PROGRAMFILES64\CoralPinyin-Win7"
    SetShellVarContext all
    SetRegView 32
    System::Call 'kernel32::CreateMutexW(p0,i0,w "Global\${CORAL_ID_INSTALLATION_MUTEX}") p.r0 ?e'
    Pop $1
    StrCpy $machineMutex $0
    ${If} $0 == 0
    ${OrIf} $1 == 183
        !insertmacro StopWith 1618 "另一个安装程序正在运行，或无法取得安装锁。"
    ${EndIf}
    System::Call 'kernel32::CreateMutexW(p0,i0,w "${CORAL_ID_INSTALLATION_MUTEX}") p.r0 ?e'
    Pop $1
    StrCpy $mutex $0
    ${If} $0 == 0
    ${OrIf} $1 == 183
        !insertmacro StopWith 1618 "当前会话无法取得安装锁。"
    ${EndIf}
!macroend

!macro ReleaseLocks
    System::Call 'kernel32::CloseHandle(p $mutex)'
    System::Call 'kernel32::CloseHandle(p $machineMutex)'
!macroend

; 注册表视图按键显式选择，无法读取时也禁止占用。
!macro RequireAbsent key access
    System::Call 'advapi32::RegOpenKeyExW(p 0x80000002,w "${key}",i0,i ${access},*p.r1)i.r0'
    ${If} $0 == 0
        System::Call 'advapi32::RegCloseKey(p r1)'
    ${EndIf}
    ${If} $0 != 2
        !insertmacro StopWith 1638 "检测到已有安装、注册冲突或权限不足。请先检查已有版本。"
    ${EndIf}
!macroend

Function .onInit
    !insertmacro Guard
    !insertmacro RequireAbsent "${UNKEY}" 0x201
    !insertmacro RequireAbsent "${APP}" 0x201
    !insertmacro RequireAbsent "${LAUNCH}" 0x201
    !insertmacro RequireAbsent "${SVCKEY}" 0x101
    !insertmacro RequireAbsent "${CLS}" 0x201
    !insertmacro RequireAbsent "${CLS}" 0x101
    IfFileExists "$INSTDIR\*.*" conflict
    IfFileExists "${SHORTCUT}" conflict
    Return
conflict:
    !insertmacro StopWith 1638 "安装目录或快捷方式已存在，未覆盖已有文件。"
FunctionEnd

!macro Runtime arch sysdir
    SetOutPath "$PLUGINSDIR"
    File "${REDIST}\vc_redist.${arch}.exe"
    ClearErrors
    ExecWait '"$PLUGINSDIR\vc_redist.${arch}.exe" /install /quiet /norestart' $result
    IfErrors runtime_error
    ${If} $result == 3010
    ${OrIf} $result == 1641
        !insertmacro StopWith 3010 "运行库要求重启，请重启 Windows 后重新安装。"
    ${EndIf}
    ; 已安装更新的可再发行组件时仍须核验文件及后续实际加载。
    ${If} $result != 0
    ${AndIf} $result != 1638
    ${AndIf} $result != -2147023258
        Goto runtime_error
    ${EndIf}
    IfFileExists "${sysdir}\ucrtbase.dll" 0 runtime_error
    IfFileExists "${sysdir}\vcruntime140.dll" 0 runtime_error
    IfFileExists "${sysdir}\msvcp140.dll" 0 runtime_error
!macroend

!macro RunChecked command target
    ClearErrors
    ExecWait '${command}' $result
    IfErrors ${target}
    StrCmp $result 0 +2
    Goto ${target}
!macroend

!macro RemoveOwned
    Delete "${SHORTCUT}"
    DeleteRegValue HKLM "${APP}" "${PATHVALUE}"
    DeleteRegValue HKLM "${APP}" "DisplayVersion"
    DeleteRegKey /ifempty HKLM "${APP}"
    DeleteRegValue HKLM "${LAUNCH}" "${PATHVALUE}"
    DeleteRegKey /ifempty HKLM "${LAUNCH}"
    DeleteRegKey HKLM "${UNKEY}"
!macroend

!macro RemoveFiles
    SetOutPath "$TEMP"
    !include "${CLEANUP}"
    Delete /REBOOTOK "$INSTDIR\uninstall.exe"
    RMDir /REBOOTOK "$INSTDIR"
!macroend

Section "安装"
    StrCpy $phase "VC++ x86"
    !insertmacro Runtime x86 "$WINDIR\SysWOW64"
    StrCpy $phase "VC++ x64"
    !insertmacro Runtime x64 "$WINDIR\Sysnative"
    IfFileExists "$WINDIR\Sysnative\vcruntime140_1.dll" 0 runtime_error
    StrCpy $phase "文件复制"
    ; 许可页面显示期间目录可能已被占用，不允许在现有目录上解包或回滚。
    System::Call 'kernel32::CreateDirectoryW(w "$INSTDIR",p0)i.r0'
    StrCmp $0 0 failed
    StrCpy $filesOwned 1
    ClearErrors
    SetOutPath "$INSTDIR"
    IfErrors failed
    File /r "${PAYLOAD}\*.*"
    IfErrors failed
    ; 恢复安装根目录作为后续操作的工作目录。
    SetOutPath "$INSTDIR"
    WriteUninstaller "$INSTDIR\uninstall.exe"
    IfErrors failed
    StrCpy $phase "安装信息"
    StrCpy $keysOwned 1
    WriteRegStr HKLM "${APP}" "${PATHVALUE}" "$INSTDIR"
    WriteRegStr HKLM "${APP}" "DisplayVersion" "${PRODUCT_VERSION}"
    WriteRegStr HKLM "${LAUNCH}" "${PATHVALUE}" "$INSTDIR\${CORAL_ID_SETTINGS_EXE}"
    WriteRegStr HKLM "${UNKEY}" "Dir" "$INSTDIR"
    WriteRegStr HKLM "${UNKEY}" "DisplayName" "珊瑚输入法 Win7 ${EDITION}"
    WriteRegStr HKLM "${UNKEY}" "DisplayVersion" "${PRODUCT_VERSION}"
    WriteRegStr HKLM "${UNKEY}" "DisplayIcon" "$INSTDIR\${CORAL_ID_SETTINGS_EXE}"
    WriteRegStr HKLM "${UNKEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
    CreateShortcut "${SHORTCUT}" "$INSTDIR\${CORAL_ID_SETTINGS_EXE}" "-showsetting"
    IfErrors failed
    StrCpy $phase "32 位输入法注册"
    StrCpy $attempted32 1
    !insertmacro RunChecked '"${R32}" /s "${DLL32}"' failed
    ReadRegStr $0 HKLM "${CLS}\InprocServer32" ""
    StrCmp $0 "${DLL32}" 0 failed
    StrCpy $phase "64 位输入法注册"
    StrCpy $attempted64 1
    !insertmacro RunChecked '"${R64}" /s "${DLL64}"' failed
    SetRegView 64
    ReadRegStr $0 HKLM "${CLS}\InprocServer32" ""
    SetRegView 32
    StrCmp $0 "${DLL64}" 0 failed
    StrCpy $phase "简体中文输入法启用"
    !insertmacro RunChecked '"${HELPER}" --check-profile' failed
    StrCpy $phase "服务创建、权限或启动"
    !insertmacro RunChecked '"${HELPER}" --start' failed
    !insertmacro ReleaseLocks
    DetailPrint "安装完成。请从语言栏选择珊瑚输入法。"
    Goto done
runtime_error:
    !insertmacro StopWith 1603 "$phase 安装或检查失败 ($result)。请检查 SP1、系统更新和通用运行库。"
failed:
    Call Rollback
    !insertmacro StopWith 1603 "$phase 失败 ($result)。请查看安装详情。"
done:
SectionEnd

Function Rollback
    ${If} $attempted64 == 1
        !insertmacro RunChecked '"${R64}" /s /u "${DLL64}"' incomplete
    ${EndIf}
    ${If} $attempted32 == 1
        !insertmacro RunChecked '"${R32}" /s /u "${DLL32}"' incomplete
    ${EndIf}
    ${If} $keysOwned == 1
        !insertmacro RemoveOwned
    ${EndIf}
    ${If} $filesOwned == 1
        !insertmacro RemoveFiles
    ${EndIf}
    Return
incomplete:
    DetailPrint "反注册未完成，保留程序和卸载入口，请重启后再卸载。"
FunctionEnd

Function .onInstFailed
    Call Rollback
FunctionEnd

Function un.onInit
    !insertmacro Guard
    ReadRegStr $0 HKLM "${UNKEY}" "Dir"
    ReadRegStr $1 HKLM "${APP}" "${PATHVALUE}"
    ReadRegStr $2 HKLM "${LAUNCH}" "${PATHVALUE}"
    ${If} $0 != $INSTDIR
    ${OrIf} $1 != $INSTDIR
    ${OrIf} $2 != "$INSTDIR\${CORAL_ID_SETTINGS_EXE}"
        !insertmacro StopWith 1603 "安装路径不匹配，停止卸载。"
    ${EndIf}
FunctionEnd

Section "Uninstall"
    ReadRegStr $0 HKLM "${CLS}\InprocServer32" ""
    SetRegView 64
    ReadRegStr $1 HKLM "${CLS}\InprocServer32" ""
    SetRegView 32
    ${If} $0 != ""
    ${AndIf} $0 != "${DLL32}"
        Goto conflict
    ${EndIf}
    ${If} $1 != ""
    ${AndIf} $1 != "${DLL64}"
        Goto conflict
    ${EndIf}
    !insertmacro RunChecked '"${HELPER}" --remove' failed
    ${If} $1 != ""
        !insertmacro RunChecked '"${R64}" /s /u "${DLL64}"' failed
    ${EndIf}
    ${If} $0 != ""
        !insertmacro RunChecked '"${R32}" /s /u "${DLL32}"' failed
    ${EndIf}
    !insertmacro RemoveOwned
    !insertmacro RemoveFiles
    !insertmacro ReleaseLocks
    IfRebootFlag 0 done
    SetErrorLevel 3010
    MessageBox MB_OK "部分组件仍被使用。请重启 Windows 完成卸载。" /SD IDOK
    Goto done
conflict:
    !insertmacro StopWith 1603 "已有其他版本接管输入法注册，停止卸载。"
failed:
    !insertmacro StopWith 1603 "服务移除或注销失败 ($result)，已保留安装文件，请重启后重试。"
done:
SectionEnd
