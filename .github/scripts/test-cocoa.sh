#!/bin/bash
# Run as the GUI user in a disposable session. Preserve missing preferences too.
set -euo pipefail
orientation=$(defaults read com.apple.dock orientation 2>/dev/null || true)
autohide=$(defaults read com.apple.dock autohide 2>/dev/null || true)
restore() {
    if [[ -n "$orientation" ]]; then
        defaults write com.apple.dock orientation -string "$orientation"
    else
        defaults delete com.apple.dock orientation || true
    fi
    if [[ -n "$autohide" ]]; then
        defaults write com.apple.dock autohide -bool "$autohide"
    else
        defaults delete com.apple.dock autohide || true
    fi
    killall Dock || true
}
trap restore EXIT
defaults write com.apple.dock orientation -string left
defaults write com.apple.dock autohide -bool true
killall Dock || true
QT_QPA_PLATFORM=cocoa "$@"
