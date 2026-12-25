awk '{ print ($5 == $8) ? "foreground" : "background" }' /proc/$$/stat > /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-shell/test-tmp/ben-65172-d9044eb5c2f48887365a6ce561c84992/terminal
stty -a >> /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-shell/test-tmp/ben-65172-d9044eb5c2f48887365a6ce561c84992/terminal
printf edited > "$1"
