; Makes the Windows installer. It installs for the current user only, so it needs no
; administrator password.
;   makensis -DVERSION=0.7.0 -DEXE=path/to/PulsePath.exe -DOUT=PulsePath-0.7.0-setup.exe installer/pulsepath.nsi
Unicode true
SetCompressor /SOLID lzma
!include MUI2.nsh
!include x64.nsh
!include WinVer.nsh

!define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PulsePath"
Name "PulsePath"
OutFile "${OUT}"
InstallDir "$LOCALAPPDATA\Programs\PulsePath"
InstallDirRegKey HKCU "${KEY}" "InstallLocation"
RequestExecutionLevel user
BrandingText "PulsePath ${VERSION}"
VIProductVersion "${VERSION}.0"
VIAddVersionKey ProductName "PulsePath"
VIAddVersionKey FileDescription "PulsePath installer"
VIAddVersionKey FileVersion "${VERSION}"
VIAddVersionKey ProductVersion "${VERSION}"
VIAddVersionKey LegalCopyright ""

!define MUI_ABORTWARNING
!define MUI_ICON "..\assets\logo\pulsepath.ico"
!define MUI_UNICON "..\assets\logo\pulsepath.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "side.bmp"  ; twice the usual size, so it stays sharp on dense screens
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "side.bmp"
!define MUI_WELCOMEPAGE_TEXT "PulsePath is a vector drawing program that moves to music.$\r$\n$\r$\nIt needs 64-bit Windows 10 or newer, and a graphics card with OpenGL 4.2. Most PCs from about 2013 on have that."
!define MUI_FINISHPAGE_RUN "$INSTDIR\PulsePath.exe"
!define MUI_COMPONENTSPAGE_NODESC
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; A running program can't be replaced or removed.
!macro waitUntilClosed
  ${Do}
    ${IfNot} ${FileExists} "$INSTDIR\PulsePath.exe"
      ${Break}
    ${EndIf}
    ClearErrors
    FileOpen $0 "$INSTDIR\PulsePath.exe" a
    ${IfNot} ${Errors}
      FileClose $0
      ${Break}
    ${EndIf}
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "PulsePath is open. Save your scene, close PulsePath and press Retry." /SD IDCANCEL IDRETRY +2
    Abort
  ${Loop}
!macroend

Function .onInit
  ${IfNot} ${RunningX64}
  ${OrIfNot} ${AtLeastWin10}
    MessageBox MB_ICONSTOP "PulsePath needs 64-bit Windows 10 or newer." /SD IDOK
    Abort
  ${EndIf}
FunctionEnd

Section "PulsePath" main
  SectionIn RO
  !insertmacro waitUntilClosed
  SetOutPath "$INSTDIR"
  File "/oname=PulsePath.exe" "${EXE}"
  File "/oname=Read me.md" "..\README.md"
  File "/oname=Third-party licenses.txt" "third-party-licenses.txt"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\PulsePath.lnk" "$INSTDIR\PulsePath.exe"

  ; Double-clicking a scene opens it.
  WriteRegStr HKCU "Software\Classes\.pulse" "" "PulsePath.Scene"
  WriteRegStr HKCU "Software\Classes\PulsePath.Scene" "" "PulsePath scene"
  WriteRegStr HKCU "Software\Classes\PulsePath.Scene\DefaultIcon" "" "$INSTDIR\PulsePath.exe,0"
  WriteRegStr HKCU "Software\Classes\PulsePath.Scene\shell\open\command" "" '"$INSTDIR\PulsePath.exe" "%1"'
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'

  WriteRegStr HKCU "${KEY}" "DisplayName" "PulsePath"
  WriteRegStr HKCU "${KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${KEY}" "DisplayIcon" "$INSTDIR\PulsePath.exe"
  WriteRegStr HKCU "${KEY}" "Publisher" "PulsePath"
  WriteRegStr HKCU "${KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${KEY}" "NoRepair" 1
  SectionGetSize ${main} $0
  WriteRegDWORD HKCU "${KEY}" "EstimatedSize" $0
SectionEnd

Section "Shortcut on the desktop"
  CreateShortcut "$DESKTOP\PulsePath.lnk" "$INSTDIR\PulsePath.exe"
SectionEnd

; Scenes, saved clips, palettes and the panel layout stay: they belong to the person.
Section "Uninstall"
  !insertmacro waitUntilClosed
  Delete "$INSTDIR\PulsePath.exe"
  Delete "$INSTDIR\Read me.md"
  Delete "$INSTDIR\Third-party licenses.txt"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\PulsePath.lnk"
  Delete "$DESKTOP\PulsePath.lnk"
  ReadRegStr $0 HKCU "Software\Classes\.pulse" ""
  ${If} $0 == "PulsePath.Scene"
    DeleteRegKey HKCU "Software\Classes\.pulse"
  ${EndIf}
  DeleteRegKey HKCU "Software\Classes\PulsePath.Scene"
  DeleteRegKey HKCU "${KEY}"
SectionEnd
