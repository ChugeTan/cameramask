; CameraMask Windows 安装包（Inno Setup 6）。
;
; 编译：
;   ISCC.exe /DBuildDir=<构建输出目录> /DVcRedistDir=<VC 运行库目录>
;           /DSourceDir=<windows_app 目录> /DOutDir=<输出目录>
;           windows_app\installer\camera_mask.iss
;
; 说明：本文件必须保存为 UTF-8（带 BOM），否则中文会乱码。

#define MyAppName "CameraMask"
#define MyAppNameCN "CameraMask 面部遮蔽"
#define MyAppVersion "1.0.0"
#define MyAppPublisher "CameraMask Project"
#define MyAppExeName "camera_mask_win.exe"

#ifndef BuildDir
  #error 必须通过 /DBuildDir= 指定构建输出目录
#endif
#ifndef VcRedistDir
  #error 必须通过 /DVcRedistDir= 指定 VC 运行库目录
#endif
#ifndef SourceDir
  #define SourceDir ".."
#endif
#ifndef OutDir
  #define OutDir "."
#endif

[Setup]
AppId={{8E7B2C31-4E5A-4C2E-9E6D-1A2B3C4D5E6F}
AppName={#MyAppNameCN}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
; 应用会在安装目录内写截图、录像与报告，因此默认按当前用户安装（无需管理员权限）。
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppNameCN}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
OutputDir={#OutDir}
OutputBaseFilename=CameraMask-Setup-{#MyAppVersion}-x64
Compression=lzma2/fast
SolidCompression=yes
WizardStyle=modern
DisableProgramGroupPage=yes
UninstallDisplayName={#MyAppNameCN}

[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加图标："

[Files]
Source: "{#BuildDir}\camera_mask_win.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\onnxruntime.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\onnxruntime_providers_shared.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\face_detection_yunet_2026may.onnx"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\yunet_calibration.json"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\presets.json"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\default_params.json"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\fx_digital_noise_01_d.gray"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#VcRedistDir}\msvcp140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#VcRedistDir}\msvcp140_1.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#VcRedistDir}\vcruntime140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#VcRedistDir}\vcruntime140_1.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#VcRedistDir}\concrt140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\models\LICENSE_yunet.txt"; DestDir: "{app}\licenses"; Flags: ignoreversion
Source: "{#SourceDir}\installer\THIRD_PARTY_NOTICES.txt"; DestDir: "{app}\licenses"; Flags: ignoreversion

[Icons]
Name: "{group}\{#MyAppNameCN}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\卸载 {#MyAppNameCN}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppNameCN}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "立即启动 {#MyAppNameCN}"; Flags: nowait postinstall skipifsilent
