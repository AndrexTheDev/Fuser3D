; SPDX-FileCopyrightText: 2026 the Sculper contributors
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Sculper, klassischer Installer (Inno Setup 6).
;
; Warum es diesen Installer überhaupt gibt, obwohl es ein MSIX gibt: das MSIX ist der Weg in den
; Store und der einzige, den Windows selbst aktualisiert - aber es verlangt eine
; Partner-Center-Identität, ein Zertifikat und Vertrauen, das ein neues Projekt nicht hat. Ein
; klassischer Setup läuft sofort, ohne Store, ohne Wartezeit, und ist die Rückfallebene, wenn das
; MSIX-Zertifikat abläuft.
;
; Fünf Entscheidungen, die hier festgeschrieben sind:
;
;  * **Kein Administrator.** `PrivilegesRequired=lowest` installiert nach
;    `%LOCALAPPDATA%\Programs\Sculper`, mit `PrivilegesRequiredOverridesAllowed=dialog` darf der
;    Benutzer die Installation trotzdem maschinenweit machen. Ein 3D-Programm, das nach Adminrechten
;    fragt, bevor es das erste Mal startet, verliert die Hälfte der Interessenten an dieser Stelle.
;
;  * **Die AppId ist eine Konstante** (`packaging/installer/identity.json`). Sie ist der
;    Uninstall-Schlüssel: eine neue AppId macht aus einem Update eine zweite Installation, und die
;    alte bleibt für immer liegen. `tools/packaging/installer.py --check` vergleicht beide Dateien.
;
;  * **Die .blend-Zuordnung wird angeboten, nicht genommen.** Sie steht als `OpenWithProgids` in der
;    Registry (also im „Öffnen mit"-Menü), und die echte Zuordnung schreibt nur, wer die Aufgabe
;    „associate" ankreuzt - sie ist standardmäßig **aus**. Blender-Kompatibilität ist ein
;    Produktversprechen; jemandem die Dateizuordnung still wegzunehmen gehört nicht dazu.
;
;  * **Einstellungen überleben die Deinstallation.** `{userappdata}\Sculper` wird von keinem
;    `[UninstallDelete]` berührt; wer Sculper deinstalliert und später wiederkommt, findet seine
;    Add-ons und Voreinstellungen vor. Deshalb steht im Code auch keine „alles löschen"-Option, die
;    man aus Versehen ankreuzt.
;
;  * **Signiert wird beim Bauen, nicht danach.** `SignTool={#SignToolName}` verweist auf die
;    Werkzeugdefinition, die `tools/packaging/installer.py --signtool-command` ausgibt und die
;    denselben Zeitstempeldienst benutzt wie `tools/packaging/sign.py`. Ohne Signatur warnt
;    SmartScreen bei jedem Download; das ist keine Kleinigkeit, das ist die Installation.

#define AppName "Sculper"
#define AppVersion GetEnv("SCULPER_VERSION") != "" ? GetEnv("SCULPER_VERSION") : "0.0.0-dev"
#define AppId "{{6B1D2A4E-7C3F-4E58-9A21-5D0C8B7F1E63}"
#define Publisher "Sculper Contributors"
#define PublisherUrl "https://sculper.example/"
#define UrlScheme "sculper"
#define ProgId "Sculper3D.blend"
#define SignToolName "sculper"
#define RepoRoot "..\.."
; Where the build put its binaries. The file list itself is generated (see [Files]).
#define FileRoot RepoRoot + "\build\bin"

[Setup]
AppId={#AppId}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#Publisher}
AppPublisherURL={#PublisherUrl}
AppSupportURL={#PublisherUrl}
AppUpdatesURL={#PublisherUrl}
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
AllowNoIcons=yes
; Per-user by default, machine-wide only when the user asks for it in the dialog.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
OutputDir={#RepoRoot}\build\installer
OutputBaseFilename={#AppName}-{#AppVersion}-setup
UninstallDisplayName={#AppName} {#AppVersion}
UninstallDisplayIcon={app}\sculper.exe
SetupIconFile={#RepoRoot}\branding\logo\sculper-appicon.ico
LicenseFile={#RepoRoot}\licenses\GPL-3.0.txt
; A running editor is closed and restarted by the installer instead of leaving half-replaced files
; behind - the one file-locking problem every Windows installer eventually meets.
CloseApplications=yes
RestartApplications=no
ChangesAssociations=yes
; Signing is what a release does; the CI job that checks "does this script compile at all" has no
; certificate and sets SCULPER_SKIP_SIGNING=1. An environment variable instead of a compiler switch
; because git-bash rewrites `/D...` into a drive path before ISCC ever sees it - the first version of
; this line failed with "You may not specify more than one script filename", which is what a mangled
; switch looks like from the outside.
#if GetEnv("SCULPER_SKIP_SIGNING") == ""
SignTool={#SignToolName}
#endif

[Languages]
Name: "german"; MessagesFile: "compiler:Languages\German.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
german.MsixWarning=Sculper ist auf diesem Rechner bereits als Store-App (MSIX) installiert.%n%nBeide Installationen teilen sich Einstellungen und Dateizuordnungen, und Windows aktualisiert nur die Store-App. Trotzdem klassisch installieren?
english.MsixWarning=Sculper is already installed as a Store app (MSIX) on this machine.%n%nBoth installations share settings and file associations, and Windows only updates the Store app. Install the classic version anyway?
german.DesktopIcon=Desktop-Symbol erstellen
english.DesktopIcon=Create a desktop icon
german.Associate=Blend-Dateien mit Sculper öffnen (.blend)
english.Associate=Open Blend files with Sculper (.blend)

[Tasks]
; Unchecked on purpose: the desktop icon is a preference, and the .blend association is a claim on
; somebody else's file type.
Name: "desktopicon"; Description: "{cm:DesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "associate"; Description: "{cm:Associate}"; Flags: unchecked

[Files]
; Generated from the real build by `tools/packaging/installer.py --files <dir>`; the file list is a
; build artifact, not a hand-maintained list that goes stale the first time a DLL is added.
#include "generated\files.iss"

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\sculper.exe"
Name: "{group}\{cm:UninstallProgram,{#AppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\sculper.exe"; Tasks: desktopicon

[Registry]
; The association exists as an offer first: .blend gains a ProgID in OpenWithProgids, so "Open with"
; lists Sculper next to Blender, and nothing changes for anybody who does not ask for it.
Root: HKA; Subkey: "Software\Classes\{#ProgId}"; ValueType: string; ValueName: ""; ValueData: "Sculper Scene"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\{#ProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\sculper.exe,1"
Root: HKA; Subkey: "Software\Classes\{#ProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\sculper.exe"" ""%1"""
; `OpenWithProgids` wants a *value*, not a key: `ValueType: none` creates the name without data, and
; Windows then lists nothing in "Open with" - the fresh-runner run showed the key existing with zero
; values. An empty REG_SZ is what the shell expects.
Root: HKA; Subkey: "Software\Classes\.blend\OpenWithProgids"; ValueType: string; ValueData: ""; ValueName: "{#ProgId}"; Flags: uninsdeletevalue
; And only a user who ticks the box also takes the default handler.
Root: HKA; Subkey: "Software\Classes\.blend"; ValueType: string; ValueName: ""; ValueData: "{#ProgId}"; Flags: uninsdeletevalue; Tasks: associate
; The URL scheme is what a browser link and the update check use; it belongs to the application, not
; to a file type, so it is always registered.
Root: HKA; Subkey: "Software\Classes\{#UrlScheme}"; ValueType: string; ValueName: ""; ValueData: "URL:Sculper Protocol"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\{#UrlScheme}"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\{#UrlScheme}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\sculper.exe"" ""%1"""
; What the updater reads to know what it is updating, and what it must not overwrite: the channel a
; user is on is a choice, and a stable installation must not be dragged onto the beta channel by a
; newer build.
Root: HKA; Subkey: "Software\{#AppName}\Install"; ValueType: string; ValueName: "Channel"; ValueData: "stable"
; Where it was and which version it was are facts about an installation, so they go when it goes:
; an `InstallDir` pointing at a deleted directory (or a `Version` nobody has) is worse than no value,
; because the next reader believes it. The *channel* stays - it is a choice about this user, not
; about the installation, and re-picking it after every uninstall is the kind of small insult that
; teaches people that the setting does not stick.
Root: HKA; Subkey: "Software\{#AppName}\Install"; ValueType: string; ValueName: "InstallDir"; ValueData: "{app}"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\{#AppName}\Install"; ValueType: string; ValueName: "Version"; ValueData: "{#AppVersion}"; Flags: uninsdeletevalue

[Run]
Filename: "{app}\sculper.exe"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; Deliberately empty: %APPDATA%\Sculper (settings, add-ons, recent files) and %LOCALAPPDATA%\Sculper
; (caches, logs) survive. An uninstall that silently throws away a user's configuration is the kind
; of thing that gets remembered.

[Code]
// A Store installation is a different product to Windows: same name, different identity, separate
// updates. Installing on top of it is allowed but has to be said out loud once.
function MsixPresent(): Boolean;
var
  FindRec: TFindRec;
begin
  Result := False;
  if FindFirst(ExpandConstant('{localappdata}\Packages\Sculper.Sculper3D_*'), FindRec) then
  begin
    try
      Result := FindRec.Attributes and FILE_ATTRIBUTE_DIRECTORY <> 0;
    finally
      FindClose(FindRec);
    end;
  end;
end;

function InitializeSetup(): Boolean;
begin
  Result := True;
  if MsixPresent() then
  begin
    if MsgBox(ExpandConstant('{cm:MsixWarning}'), mbConfirmation, MB_YESNO) <> IDYES then
      Result := False;
  end;
end;
