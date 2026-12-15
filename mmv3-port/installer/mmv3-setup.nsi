; MMV3 setup. Installs the game from the player's own disc or disc image, then MMV3 itself.
; No game files are included: they are read from the disc the player chooses.
;   makensis -DVERSION=0.9.0 -DBUNDLE=../build/mmv3-0.9.0-win32.zip -DHELPER=../build/mmv3-setup-helper.exe mmv3-setup.nsi

Unicode true
SetCompressor /SOLID lzma

!ifndef VERSION
  !define VERSION "0.9.0"
!endif
!ifndef REPO
  !define REPO "T3chnobone/MMV3"
!endif
!ifndef BUNDLE
  !define BUNDLE "../build/mmv3-${VERSION}-win32.zip"
!endif
!ifndef HELPER
  !define HELPER "../build/mmv3-setup-helper.exe"
!endif
!ifndef OUTDIR
  !define OUTDIR "../build"
!endif
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\MMV3"

Name "MMV3"
Caption "MMV3 ${VERSION} Setup"
OutFile "${OUTDIR}/MMV3-Setup-${VERSION}.exe"
InstallDir "C:\Games\MMV3"
InstallDirRegKey HKLM "${UNINST_KEY}" "InstallLocation"
RequestExecutionLevel admin
BrandingText "MMV3 ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "MMV3"
VIAddVersionKey "FileDescription" "MMV3 Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "MMV3 contributors"

!include "MUI2.nsh"
!include "nsDialogs.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"

!define MUI_ICON "../res/mmv3.ico"
!define MUI_UNICON "../res/mmv3.ico"
!define MUI_ABORTWARNING

!define MUI_WELCOMEPAGE_TITLE "Welcome to MMV3 ${VERSION} Setup"
!define MUI_WELCOMEPAGE_TEXT "This sets up the 1998 PC racing game with MMV3: widescreen, modern gamepads for up to 8 players, shaders and HD textures.$\r$\n$\r$\nSetup does not contain the game. You need your own original disc, or a disc image you made from it (.iso, .cue/.bin, .img or .mdf). Setup copies the game's graphics, textures, videos, music and sound effects from it, then downloads the newest MMV3 release from GitHub.$\r$\n$\r$\nClick Next to continue."
!insertmacro MUI_PAGE_WELCOME
Page custom DiscPage DiscPageLeave
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE DirLeave
!insertmacro MUI_PAGE_DIRECTORY
Page custom HdPage HdPageLeave
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\MICRO.EXE"
!define MUI_FINISHPAGE_RUN_TEXT "Play MMV3 now"
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\README-mmv3.md"
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Show the MMV3 readme"
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

Var Dialog
Var DiscField
Var DiscPath
Var Found
Var HdCheck
Var Hd2
Var Hd3
Var Hd4
Var Upscale
Var Scale

; ------------------------------------------------------------------ disc page
Function FindDisc
  ; $9 = drive root, e.g. "E:\"
  ${If} ${FileExists} "$9LEVELS\CARS.BIN"
    StrCpy $Found $9
    Push "StopGetDrives"
    Return
  ${EndIf}
  Push ""
FunctionEnd

Function DiscPage
  !insertmacro MUI_HEADER_TEXT "Your game disc" "Choose the disc image or the drive with the disc in it."
  nsDialogs::Create 1018
  Pop $Dialog
  ${If} $Dialog == error
    Abort
  ${EndIf}
  ${If} $DiscPath == ""
    StrCpy $Found ""
    ${GetDrives} "CDROM" "FindDisc"
    StrCpy $DiscPath $Found
  ${EndIf}

  ${NSD_CreateLabel} 0 0 100% 36u "Choose your disc image (.iso, .cue, .bin, .img or .mdf), or the drive or folder that has the game disc in it. Setup checks that it really is the game before anything is copied."
  Pop $0
  ${NSD_CreateText} 0 42u 100% 13u "$DiscPath"
  Pop $DiscField
  ${NSD_CreateButton} 0 60u 110u 15u "Choose a disc image..."
  Pop $0
  ${NSD_OnClick} $0 BrowseImage
  ${NSD_CreateButton} 116u 60u 110u 15u "Choose a drive or folder..."
  Pop $0
  ${NSD_OnClick} $0 BrowseFolder
  ${NSD_CreateLabel} 0 86u 100% 50u "Music: the game's music is stored as audio tracks on the disc. A .iso file only holds the data track, so with a .iso the game installs without music. Use a .cue/.bin image or the disc itself to get the music too."
  Pop $0
  nsDialogs::Show
FunctionEnd

Function BrowseImage
  ${NSD_GetText} $DiscField $0
  nsDialogs::SelectFileDialog open "$0" "Disc images (*.iso;*.cue;*.bin;*.img;*.mdf)|*.iso;*.cue;*.bin;*.img;*.mdf|All files (*.*)|*.*"
  Pop $0
  ${If} $0 != ""
    ${NSD_SetText} $DiscField $0
  ${EndIf}
FunctionEnd

Function BrowseFolder
  nsDialogs::SelectFolderDialog "Choose the drive with the game disc in it, or a folder with a copy of the disc" ""
  Pop $0
  ${If} $0 != error
  ${AndIf} $0 != ""
    ${NSD_SetText} $DiscField $0
  ${EndIf}
FunctionEnd

Function DiscPageLeave
  ${NSD_GetText} $DiscField $DiscPath
  ${If} $DiscPath == ""
    MessageBox MB_ICONEXCLAMATION|MB_OK "Choose your disc image, or the drive with the game disc in it."
    Abort
  ${EndIf}
  InitPluginsDir
  File "/oname=$PLUGINSDIR\mmv3-setup-helper.exe" "${HELPER}"
  Banner::show /NOUNLOAD "Checking the disc..."
  nsExec::ExecToStack '"$PLUGINSDIR\mmv3-setup-helper.exe" probe "$DiscPath"'
  Pop $0
  Pop $1
  Banner::destroy
  ${If} $0 != 0
    MessageBox MB_ICONSTOP|MB_OK "This is not a disc setup can install from.$\r$\n$\r$\n$1"
    Abort
  ${EndIf}
  MessageBox MB_ICONINFORMATION|MB_OKCANCEL "The disc checked out:$\r$\n$\r$\n$1$\r$\nClick OK to continue." IDOK +2
  Abort
FunctionEnd

; ------------------------------------------------------------------ HD textures page
Function HdPage
  !insertmacro MUI_HEADER_TEXT "HD textures (optional)" "Make sharper textures from your own copy of the game."
  nsDialogs::Create 1018
  Pop $Dialog
  ${If} $Scale == ""
    StrCpy $Scale 4
    StrCpy $Upscale 0
  ${EndIf}
  ${NSD_CreateLabel} 0 0 100% 44u "Setup can save every texture from the game you are installing and upscale it with AI (Real-ESRGAN) on your graphics card. The HD textures are made on this PC from your own disc, and the game uses them automatically. Nothing is uploaded."
  Pop $0
  ${NSD_CreateCheckbox} 0 48u 100% 12u "Make HD textures after installing"
  Pop $HdCheck
  ${If} $Upscale == 1
    ${NSD_Check} $HdCheck
  ${EndIf}
  ${NSD_CreateLabel} 12u 64u 40u 12u "Scale:"
  Pop $0
  ${NSD_CreateRadioButton} 52u 63u 50u 12u "2x"
  Pop $Hd2
  ${NSD_CreateRadioButton} 104u 63u 50u 12u "3x"
  Pop $Hd3
  ${NSD_CreateRadioButton} 156u 63u 90u 12u "4x (sharpest)"
  Pop $Hd4
  ${If} $Scale == 2
    ${NSD_Check} $Hd2
  ${ElseIf} $Scale == 3
    ${NSD_Check} $Hd3
  ${Else}
    ${NSD_Check} $Hd4
  ${EndIf}
  ${NSD_CreateLabel} 0 84u 100% 50u "Needs a graphics card with a Vulkan driver (any recent NVIDIA, AMD or Intel GPU). It downloads the upscaler (about 45 MB) from GitHub and can take from a few minutes to half an hour; a window shows its progress. You can also do this later: see textures\README.txt in the game folder."
  Pop $0
  nsDialogs::Show
FunctionEnd

Function HdPageLeave
  ${NSD_GetState} $HdCheck $0
  ${If} $0 == ${BST_CHECKED}
    StrCpy $Upscale 1
  ${Else}
    StrCpy $Upscale 0
  ${EndIf}
  ${NSD_GetState} $Hd2 $0
  ${NSD_GetState} $Hd3 $1
  ${If} $0 == ${BST_CHECKED}
    StrCpy $Scale 2
  ${ElseIf} $1 == ${BST_CHECKED}
    StrCpy $Scale 3
  ${Else}
    StrCpy $Scale 4
  ${EndIf}
FunctionEnd

; ------------------------------------------------------------------ install folder
Function DirLeave
  ; The game saves its progress next to MICRO.EXE, which Program Files does not allow.
  StrLen $1 $PROGRAMFILES
  StrCpy $0 $INSTDIR $1
  StrLen $3 $PROGRAMFILES64
  StrCpy $2 $INSTDIR $3
  ${If} $0 == $PROGRAMFILES
  ${OrIf} $2 == $PROGRAMFILES64
    MessageBox MB_ICONEXCLAMATION|MB_OK "Please choose a folder outside Program Files (for example C:\Games\MMV3). The game saves your progress in its own folder, and Windows does not let it write there."
    Abort
  ${EndIf}
FunctionEnd

; ------------------------------------------------------------------ install
Section "MMV3" SecMain
  SectionIn RO
  SetOutPath "$INSTDIR"
  InitPluginsDir
  File "/oname=$PLUGINSDIR\mmv3-setup-helper.exe" "${HELPER}"
  File "/oname=$PLUGINSDIR\mmv3-bundled.zip" "${BUNDLE}"

  DetailPrint "Copying the game from $DiscPath..."
  nsExec::ExecToLog '"$PLUGINSDIR\mmv3-setup-helper.exe" extract "$DiscPath" "$INSTDIR"'
  Pop $0
  ${If} $0 != 0
    MessageBox MB_ICONSTOP|MB_OK "The game could not be copied from the disc (error $0). Click Show details for more."
    Abort "Copying the game failed."
  ${EndIf}

  DetailPrint "Getting the newest MMV3 release..."
  nsExec::ExecToLog '"$PLUGINSDIR\mmv3-setup-helper.exe" fetch "${REPO}" "$INSTDIR" "$PLUGINSDIR\mmv3-bundled.zip"'
  Pop $0
  ${If} $0 != 0
    MessageBox MB_ICONSTOP|MB_OK "MMV3 could not be installed (error $0). Click Show details for more."
    Abort "Installing MMV3 failed."
  ${EndIf}

  ${If} $Upscale == 1
    Call MakeHdTextures
  ${EndIf}

  File "/oname=$INSTDIR\mmv3.ico" "../res/mmv3.ico"
  WriteUninstaller "$INSTDIR\Uninstall MMV3.exe"

  SetShellVarContext all
  CreateDirectory "$SMPROGRAMS\MMV3"
  CreateShortcut "$SMPROGRAMS\MMV3\MMV3.lnk" "$INSTDIR\MICRO.EXE" "" "$INSTDIR\mmv3.ico" 0
  CreateShortcut "$SMPROGRAMS\MMV3\MMV3 settings (mmv3.ini).lnk" "$INSTDIR\mmv3.ini"
  CreateShortcut "$SMPROGRAMS\MMV3\Uninstall MMV3.lnk" "$INSTDIR\Uninstall MMV3.exe"
  CreateShortcut "$DESKTOP\MMV3.lnk" "$INSTDIR\MICRO.EXE" "" "$INSTDIR\mmv3.ico" 0

  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "MMV3"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "MMV3 contributors"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\mmv3.ico"
  WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINST_KEY}" "URLInfoAbout" "https://github.com/${REPO}"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall MMV3.exe"'
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  WriteRegDWORD HKLM "${UNINST_KEY}" "EstimatedSize" $0
SectionEnd

Function MakeHdTextures
  DetailPrint "Saving the game's textures..."
  ${IfNot} ${FileExists} "$INSTDIR\textures\texdump.exe"
    DetailPrint "texdump.exe is missing from this MMV3 release; skipping HD textures."
    Return
  ${EndIf}
  nsExec::ExecToLog '"$INSTDIR\textures\texdump.exe" --no-pause "$INSTDIR"'
  Pop $0
  ${If} $0 != 0
    MessageBox MB_ICONEXCLAMATION|MB_OK "The game's textures could not be saved (error $0), so no HD textures were made. The game is installed and works without them."
    Return
  ${EndIf}
  DetailPrint "Downloading the texture upscaler..."
  nsExec::ExecToLog '"$PLUGINSDIR\mmv3-setup-helper.exe" fetch-asset "${REPO}" upscaler "$INSTDIR\textures"'
  Pop $0
  ${If} $0 != 0
  ${OrIfNot} ${FileExists} "$INSTDIR\textures\upscale.exe"
    MessageBox MB_ICONEXCLAMATION|MB_OK "The texture upscaler could not be downloaded, so no HD textures were made. The game is installed and works without them."
    Return
  ${EndIf}
  DetailPrint "Upscaling the textures at $Scale times the size (a window shows the progress)..."
  ExecWait '"$INSTDIR\textures\upscale.exe" --scale $Scale --yes --no-pause' $0
  ${If} $0 != 0
    MessageBox MB_ICONEXCLAMATION|MB_OK "The upscaler stopped with error $0 (see textures\upscale-log.txt). Updating the graphics driver usually fixes it. The game is installed and works without HD textures."
  ${Else}
    DetailPrint "HD textures are ready in $INSTDIR\textures\upscaled."
  ${EndIf}
FunctionEnd

; ------------------------------------------------------------------ uninstall
Section "Uninstall"
  SetShellVarContext all
  Delete "$DESKTOP\MMV3.lnk"
  RMDir /r "$SMPROGRAMS\MMV3"

  ; The game's files from the disc
  RMDir /r "$INSTDIR\LEVELS"
  RMDir /r "$INSTDIR\STREAMS"
  RMDir /r "$INSTDIR\TUNES"
  RMDir /r "$INSTDIR\LOGOS"
  RMDir /r "$INSTDIR\music"
  Delete "$INSTDIR\MICRO.*"
  Delete "$INSTDIR\SMACKW32.DLL"
  Delete "$INSTDIR\*.SMK"
  Delete "$INSTDIR\*.AVI"
  Delete "$INSTDIR\HELP.TXT"
  ; MMV3
  Delete "$INSTDIR\ddraw.dll"
  Delete "$INSTDIR\README-mmv3.md"
  Delete "$INSTDIR\mmv3.ico"
  Delete "$INSTDIR\mmv3.ini.new"
  Delete "$INSTDIR\mmv3.log"
  RMDir /r "$INSTDIR\shaders"

  MessageBox MB_YESNO|MB_ICONQUESTION "Also delete your saved characters, settings, screenshots and texture packs?" IDNO keep
  Delete "$INSTDIR\SAVETEST.BIN"
  Delete "$INSTDIR\mmv3.ini"
  Delete "$INSTDIR\mmv3_*.bmp"
  RMDir /r "$INSTDIR\textures"
  RMDir /r "$INSTDIR\luts"
  keep:
  Delete "$INSTDIR\Uninstall MMV3.exe"
  RMDir "$INSTDIR"
  DeleteRegKey HKLM "${UNINST_KEY}"
SectionEnd
