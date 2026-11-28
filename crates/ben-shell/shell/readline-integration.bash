# Spike: lets Ben read and replace bash's readline buffer.
# Loaded with --init-file, so the user's ~/.bashrc is not read.

__ben_report_line() {
    local hex
    hex=$(printf '%s' "$READLINE_LINE" | od -An -tx1 | tr -d ' \n')
    printf '\033]7777;line=%s;point=%s\007' "$hex" "$READLINE_POINT"
}

__ben_replace_line() {
    local hex line
    IFS= read -r hex < "$BEN_REPLACE_FIFO" || return
    printf -v line '%b' "$(printf '%s' "$hex" | sed 's/../\\x&/g')"
    READLINE_LINE=$line
    READLINE_POINT=${#line}
}

bind -x '"\C-x\C-a": __ben_report_line'
bind -x '"\C-x\C-b": __ben_replace_line'
