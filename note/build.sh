#!/bin/zsh
# Prints note.html to a PDF with a throwaway Chrome profile.
cd "${0:h}"
P=$(mktemp -d)
"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --headless=new --disable-gpu --user-data-dir="$P" --no-pdf-header-footer --print-to-pdf=maker-pnl-note.pdf "file://$PWD/note.html" 2>/dev/null &
C=$!
for i in {1..30}; do [[ -s maker-pnl-note.pdf ]] && break; sleep 1; done
sleep 1; kill $C 2>/dev/null; wait $C 2>/dev/null
rm -rf "$P"
