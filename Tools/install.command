#!/bin/bash
# Double-click to install Tube-Tone VCA-2B for this user.
cd "$(dirname "$0")" || exit 1
NAME="Tube-Tone VCA-2B"
mkdir -p ~/Library/Audio/Plug-Ins/Components ~/Library/Audio/Plug-Ins/VST3
rm -rf ~/Library/Audio/Plug-Ins/Components/"$NAME.component" ~/Library/Audio/Plug-Ins/VST3/"$NAME.vst3"
cp -R "$NAME.component" ~/Library/Audio/Plug-Ins/Components/
cp -R "$NAME.vst3" ~/Library/Audio/Plug-Ins/VST3/
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/"$NAME.component" ~/Library/Audio/Plug-Ins/VST3/"$NAME.vst3" 2>/dev/null
if [ -d "VCA2B Capture.app" ]; then
    rm -rf ~/Applications/"VCA2B Capture.app"; mkdir -p ~/Applications
    cp -R "VCA2B Capture.app" ~/Applications/
    xattr -dr com.apple.quarantine ~/Applications/"VCA2B Capture.app" 2>/dev/null
fi
killall -9 AudioComponentRegistrar 2>/dev/null
echo "Installed. Restart Logic and look under Audio Units > Norcoast Audio > $NAME."
