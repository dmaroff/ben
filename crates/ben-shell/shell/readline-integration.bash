# Ben's readline integration, loaded with bash --init-file.
#
# The user's ~/.bashrc is read first, so their configuration applies as usual. Ben's
# bindings come last, so they take precedence over any conflicting bindings.
#
# Ben writes one command per line to the named pipe in $BEN_COMMAND_FIFO, then presses a
# key:
#   read <request>
#   replace <request> <hex>
# Each key takes the most recent command in the pipe and acts only if it matches the key.
# Replies are bash line messages that repeat the request number.

if [ -r "$HOME/.bashrc" ]; then
    . "$HOME/.bashrc"
fi

# Opened read-write, which on Linux does not block, so bash never waits for Ben. Ben's
# writes stay in the pipe until bash reads them.
if [ -n "$BEN_COMMAND_FIFO" ]; then
    exec {BEN_COMMAND_FD}<>"$BEN_COMMAND_FIFO"
fi

# Prints the most recent command waiting in the pipe and discards any older ones. Ben
# writes each command just before its key, so the latest one is the one for this press.
__ben_latest_command() {
    local latest=
    [ -n "$BEN_COMMAND_FD" ] || return
    while read -r -t 0 -u "$BEN_COMMAND_FD"; do
        IFS= read -r -u "$BEN_COMMAND_FD" latest
    done
    printf '%s' "$latest"
}

# Sends Ben the current line and cursor, tagged with the request number.
__ben_print_line() {
    local hex
    hex=$(printf '%s' "$READLINE_LINE" | od -An -tx1 | tr -d ' \n')
    printf '\033]7777;request=%s;line=%s;point=%s\007' "$1" "$hex" "$READLINE_POINT"
}

__ben_send_line() {
    local kind request
    read -r kind request <<< "$(__ben_latest_command)"
    [ "$kind" = read ] || return
    __ben_print_line "$request"
}

# Replaces the line, then sends the new line back so Ben can check the result.
__ben_replace_line() {
    local kind request hex line
    read -r kind request hex <<< "$(__ben_latest_command)"
    [ "$kind" = replace ] || return
    printf -v line '%b' "$(printf '%s' "$hex" | sed 's/../\\x&/g')"
    READLINE_LINE=$line
    READLINE_POINT=$(( ${#hex} / 2 ))
    __ben_print_line "$request"
}

bind -x '"\C-x\C-a": __ben_send_line'
bind -x '"\C-x\C-b": __ben_replace_line'
