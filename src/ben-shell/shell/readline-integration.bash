# Ben's readline integration, loaded with bash --init-file.
#
# Setup takes the session token first, before ~/.bashrc can start any program. Then the
# user's ~/.bashrc is read, so their configuration applies as usual. Ben's bindings come
# last, so they take precedence over any conflicting bindings. If the token cannot be
# taken, the integration is disabled: the pipe is not opened and no bindings are
# installed, so bash neither sends nor accepts Ben messages.
#
# Ben passes these environment variables. All are removed before ~/.bashrc runs, so no
# program started from the shell inherits them:
#   BEN_SESSION_TOKEN_FILE  a one-time file holding the token. Deleted once read.
#   BEN_COMMAND_FIFO        the named pipe that carries Ben's commands.
#   BEN_HINT_SGR            the colour of Ben's prompt mark, as SGR parameters (digits and
#                           ";"), or empty for none. Without it, there is no mark.
#   BEN_AI_SHORTCUT         the AI shortcut in readline's notation, from Ben's list of
#                           supported keys: \C-], \C-@, \C-^, or \eOQ to \e[20~ for F2 to F9.
#                           Anything else, or nothing, binds no AI shortcut.
#   BEN_AI_SHORTCUT_NAME    the shortcut's name, such as Ctrl+], for the conflict message.
# Everything else Ben defines in bash is named __ben_*.
#
# Ben writes one command per line to the pipe, then presses a key:
#   <token> read <request>
#   <token> replace <request> <hex>
#   <token> place <request> <expiry> <expected hex> <command hex>
#   <token> recall <request> <expiry> <expected hex or -> <request hex or ->
# Each key takes the most recent command in the pipe, and acts only if it carries the
# session token and matches the key. Replies are bash line messages that start with the
# token and repeat the request number; a placement's reply also says what was done.
#
# The token is expanded only inside functions that turn off tracing (set -x) first, so it
# is never printed except inside a message, which Ben removes from the display.

# Bash 4.4 or later, as Ben checks before starting bash: the code below needs `local -`
# (4.4) and `{var}<>` (4.1). On an older bash the integration is disabled, but ~/.bashrc
# is still read, so the shell stays usable. Bash reads a sourced file one command at a
# time, so after `return` an old bash never parses the newer syntax below. The token file
# is not read; Ben removes it with the session directory.
if (( BASH_VERSINFO[0] < 4 || (BASH_VERSINFO[0] == 4 && BASH_VERSINFO[1] < 4) )); then
    printf 'ben: shell integration disabled: bash %s is older than 4.4\n' "$BASH_VERSION" >&2
    unset BEN_SESSION_TOKEN_FILE BEN_COMMAND_FIFO BEN_HINT_SGR BEN_AI_SHORTCUT BEN_AI_SHORTCUT_NAME
    if [ -r "$HOME/.bashrc" ]; then
        . "$HOME/.bashrc"
    fi
    return
fi

# Reads the token from its file, checks it, and deletes the file. On success, sets the
# global __ben_session_token; otherwise sets __ben_setup_error and fails. A file that does
# not hold a valid token is left alone. `local -` restores the caller's shell options on
# return. Until then, tracing and automatic export (set -a) are off, so the token is
# neither printed nor exported.
__ben_take_token() {
    local -
    set +x +a
    local file=${BEN_SESSION_TOKEN_FILE-} token=
    if [ -z "$file" ]; then
        __ben_setup_error='no session token file was given'
        return 1
    fi
    if [ -L "$file" ] || [ ! -f "$file" ]; then
        __ben_setup_error='the session token file is missing'
        return 1
    fi
    # Read by bash itself, through a redirection: no other program sees the token.
    if ! { IFS= read -r token < "$file"; } 2>/dev/null ||
        [[ ! $token =~ ^[0-9a-f]{32}$ ]]; then
        __ben_setup_error='the session token file is not valid'
        return 1
    fi
    rm -f -- "$file"
    if [ -e "$file" ] || [ -L "$file" ]; then
        __ben_setup_error='the session token file could not be deleted'
        return 1
    fi
    __ben_session_token=$token
}

__ben_session_token=
__ben_command_fifo=${BEN_COMMAND_FIFO-}
__ben_mark_wanted=${BEN_HINT_SGR+1}
__ben_mark_style=${BEN_HINT_SGR-}
# Only digits and ";" may reach PS1, where anything else could be expanded.
[[ $__ben_mark_style =~ ^[0-9\;]*$ ]] || __ben_mark_style=
# The key goes into a `bind` command, so only the forms of Ben's supported keys are taken.
__ben_ai_shortcut=${BEN_AI_SHORTCUT-}
__ben_ai_shortcut_name=${BEN_AI_SHORTCUT_NAME-}
__ben_pattern='^(\\C-[]@^]|\\eO[QRS]|\\e\[1[5789]~|\\e\[20~)$'
[[ $__ben_ai_shortcut =~ $__ben_pattern ]] || __ben_ai_shortcut=
__ben_pattern='^[]^+[:alnum:]]{1,16}$'
[[ $__ben_ai_shortcut_name =~ $__ben_pattern ]] || __ben_ai_shortcut=
unset __ben_pattern
# Not exported, even if automatic export (set -a) is on.
export -n __ben_session_token __ben_command_fifo __ben_mark_wanted __ben_mark_style \
    __ben_ai_shortcut __ben_ai_shortcut_name
if ! __ben_take_token; then
    printf 'ben: shell integration disabled: %s\n' "$__ben_setup_error" >&2
fi
# Read-only, so ~/.bashrc cannot change or unset it. Empty if setup failed.
readonly __ben_session_token
unset BEN_SESSION_TOKEN_FILE BEN_COMMAND_FIFO BEN_HINT_SGR BEN_AI_SHORTCUT BEN_AI_SHORTCUT_NAME \
    __ben_setup_error
unset -f __ben_take_token

# Reports this bash's version to Ben, once, for the machine fingerprint (FP-1). Sent before
# ~/.bashrc runs, so the user's startup files cannot change it first. Sent only with a
# token, and only if the version is a plain version string; otherwise Ben keeps `unknown`.
__ben_send_version() {
    local -
    set +x
    local LC_ALL=C pattern='^[[:alnum:]._()+-]{1,64}$'
    (( ${#__ben_session_token} > 0 )) && [[ $BASH_VERSION =~ $pattern ]] || return 0
    printf '\033]7777;token=%s;version=%s\007' "$__ben_session_token" "$BASH_VERSION"
}
__ben_send_version
unset -f __ben_send_version

if [ -r "$HOME/.bashrc" ]; then
    . "$HOME/.bashrc"
fi

# Opened read-write, which on Linux does not block, so bash never waits for Ben. Ben's
# writes stay in the pipe until bash reads them. Without a token the pipe stays closed,
# so Ben's writes fail at once instead of waiting for a reply. Only the token's length is
# tested here, because tracing may be on: a trace shows expanded values.
if (( ${#__ben_session_token} > 0 )) && [ -n "$__ben_command_fifo" ]; then
    exec {__ben_command_fd}<>"$__ben_command_fifo"
fi

# The longest line sent to Ben, in bytes. Its message, hex-encoded, must fit within Ben's
# 16 KiB message limit. A longer message would be displayed, token included.
__ben_max_line_bytes=8000

# Reads the most recent command waiting in the pipe into the caller's local variables
# token, kind, request and hex, and discards any older ones. Ben writes each command just
# before its key, so the latest one is the one for this press. The fields are read
# straight from the pipe: a here-string could put the token in a temporary file.
__ben_read_latest_command() {
    token= kind= request= hex=
    [ -n "${__ben_command_fd-}" ] || return
    while read -r -t 0 -u "$__ben_command_fd"; do
        read -r -u "$__ben_command_fd" token kind request hex
    done
}

# Succeeds only if $1 is this session's token. Without a token, nothing is authentic.
__ben_is_authentic() {
    [ -n "$__ben_session_token" ] && [ "$1" = "$__ben_session_token" ]
}

# Sets the caller's local variables hex, to the current line hex-encoded, and point, to the
# cursor's byte offset in it. Fails if the line is too long for a message.
#
# READLINE_POINT counts characters in bash's locale (observed on bash 5.2.21 under
# C.UTF-8), but the protocol counts bytes, because only bash knows its locale. So the
# text before the cursor is taken in the active locale, and its length is then measured
# under a function-local LC_ALL=C, where ${#var} counts bytes. Bash restores the locale
# when the function returns.
__ben_encode_line() {
    local prefix=${READLINE_LINE:0:READLINE_POINT}
    local LC_ALL=C
    # -v: without it, od replaces repeated 16-byte rows with "*".
    hex=$(printf '%s' "$READLINE_LINE" | od -An -v -tx1 | tr -d ' \n')
    point=${#prefix}
    (( ${#hex} <= 2 * __ben_max_line_bytes ))
}

# Sends Ben the current line and cursor, tagged with the token and the request number.
# Sends nothing if the line is too long for a message.
__ben_print_line() {
    local hex point
    __ben_encode_line || return
    printf '\033]7777;token=%s;request=%s;line=%s;point=%s\007' \
        "$__ben_session_token" "$1" "$hex" "$point"
}

__ben_send_line() {
    local -
    set +x
    local token kind request hex
    __ben_read_latest_command
    __ben_is_authentic "$token" && [ "$kind" = read ] || return
    __ben_print_line "$request"
}

# The replace key: `replace` replaces the line unconditionally, then sends the new line back
# so Ben can check the result (not used by the running application); `place` places a
# suggestion, and `recall` a recalled request, only if the line is still what Ben expects
# (below).
__ben_replace_line() {
    local -
    # Automatic export (set -a) would export the placement's state.
    set +x +a
    local token kind request hex line
    __ben_read_latest_command
    __ben_is_authentic "$token" || return
    if [ "$kind" = place ] || [ "$kind" = recall ]; then
        __ben_place "$request" "$hex" "$kind"
        return
    fi
    [ "$kind" = replace ] || return
    printf -v line '%b' "$(printf '%s' "$hex" | sed 's/../\\x&/g')"
    READLINE_LINE=$line
    # At the end of the line, in characters of the active locale, as READLINE_POINT counts.
    READLINE_POINT=${#line}
    __ben_print_line "$request"
}

# Placement (SUG-1, SUG-9) and the toggle (SUG-10). What the last placement replaced first,
# the question, what it placed, the suggestion, and which of the two the AI shortcut last
# left on the line: `command`, `question`, or nothing once they are forgotten. They are kept
# only in this shell, for this command line: forgotten at every prompt, and by the AI
# shortcut when the line is neither of them. Nothing is added to the history.
__ben_question=
__ben_suggestion=
__ben_shown=
# The highest request number a placement has served: each is served once, whatever the
# outcome.
__ben_last_place=0

# Sets the caller's local variable decoded to the bytes the lowercase hex $1 encodes. Fails,
# with decoded empty, if $1 is not such an encoding.
__ben_decode_hex() {
    decoded=
    [[ $1 =~ ^([0-9a-f]{2})*$ ]] || return
    printf -v decoded '%b' "$(printf '%s' "$1" | sed 's/../\\x&/g')"
}

# Sets the caller's local variable now to the time in microseconds since the epoch. Before
# bash 5.0, which has no EPOCHREALTIME, only to the second, so a placement may be accepted up
# to a second after its expiry.
__ben_now_microseconds() {
    if [[ -n ${EPOCHREALTIME-} ]]; then
        # The decimal point depends on the locale.
        now=${EPOCHREALTIME//[!0-9]/}
    else
        printf -v now '%(%s)T' -1
        now=${now}000000
    fi
}

# Places the command for request $1, whose other fields are $2: `<expiry> <expected hex>
# <command hex>`. Only if the request has not been served, has not expired (microseconds since
# the epoch), no input is queued behind the key, and the line is still exactly the expected
# text, does it replace the line, with the cursor at the end. It never runs anything. It always
# replies, with the outcome and the line as it leaves it:
#   `placement;request=<n>;outcome=<o>;mode=<emacs|vi>;line=<hex>;point=<n>`
# where the outcome is placed, used, invalid, expired, typing or changed. A placement over the
# last suggestion, when cycling, keeps the question.
#
# With $3 `recall` (AIH-12, D-47), the same checks and reply place a recalled request, or the
# empty line, and `-` stands for an empty expected line or an empty result. A recalled
# request is the user's own text, not a suggestion: the question and the suggestion are
# forgotten, so the AI shortcut over it is a new request, never a toggle.
__ben_place() {
    local request=$1 kind=${3-place} expiry expected command decoded now outcome=placed mode=emacs hex point
    local field='[0-9a-f]+'
    [[ $kind == recall ]] && field='-|[0-9a-f]+'
    [[ $request =~ ^[0-9]{1,18}$ ]] || return
    [[ -o vi ]] && mode=vi
    if (( 10#$request <= __ben_last_place )); then
        outcome=used
    else
        __ben_last_place=$(( 10#$request ))
        # The fields are copied before __ben_decode_hex, whose own match replaces BASH_REMATCH.
        if [[ $2 =~ ^([0-9]{1,18})\ ($field)\ ($field)$ ]] &&
            expiry=${BASH_REMATCH[1]} expected=${BASH_REMATCH[2]#-} command=${BASH_REMATCH[3]#-} &&
            __ben_decode_hex "$expected" && expected=$decoded &&
            __ben_decode_hex "$command" && command=$decoded; then
            __ben_now_microseconds
            if (( now > 10#$expiry )); then
                outcome=expired
            elif read -t 0; then
                outcome=typing
            elif [[ $READLINE_LINE != "$expected" ]]; then
                outcome=changed
            else
                if [[ $kind == recall ]]; then
                    __ben_question= __ben_suggestion= __ben_shown=
                else
                    if [[ -z $__ben_suggestion || $expected != "$__ben_suggestion" ]]; then
                        __ben_question=$expected
                    fi
                    __ben_suggestion=$command
                    __ben_shown=command
                fi
                READLINE_LINE=$command
                # At the end, in characters of the active locale, as READLINE_POINT counts.
                READLINE_POINT=${#READLINE_LINE}
            fi
        else
            outcome=invalid
        fi
    fi
    __ben_encode_line || hex= point=0
    printf '\033]7777;token=%s;placement;request=%s;outcome=%s;mode=%s;line=%s;point=%s\007' \
        "$__ben_session_token" "$request" "$outcome" "$mode" "$hex" "$point"
}

# Prompt state. Bash announces each prompt and each command start with an authenticated
# message, so Ben knows whether readline is reading a command line.
__ben_prompt() {
    local -
    # Automatic export (set -a) would export what is assigned here.
    set +x +a
    __ben_question= __ben_suggestion= __ben_shown=
    printf '\033]7777;token=%s;prompt\007' "$__ben_session_token"
    __ben_mark_prompt
}

# Ben's prompt mark: β and a space in front of the user's prompt, in Ben's colour. It is
# added to PS1 before each prompt, after the user's own hooks have run, so a prompt that a
# hook rebuilds gets it too; PS1 is not exported by Ben, and the mark ends with bash.
#   - Where the locale does not take β as one character, readline would count it as two
#     columns and misplace the cursor, so the mark is -B instead. The locale is checked
#     at each prompt, since ~/.bashrc or the user may change it.
#   - The colour codes are inside \[ \], so readline does not count them, and only the
#     foreground colour is reset (39) after the mark: the user's prompt keeps its own.
#   - Leading newlines of PS1, as \n or as newline characters, stay first, so the mark is
#     on the line of the prompt.
#   - A mark from an earlier prompt, β or -B, is replaced, never repeated.
__ben_mark_prompt() {
    [[ -n $__ben_mark_wanted ]] || return 0
    local beta=$'\xce\xb2' symbol=-B on= off= old lead= rest=${PS1-}
    if (( ${#beta} == 1 )); then
        symbol=$beta
    fi
    if [[ -n $__ben_mark_style ]]; then
        on='\[\e['$__ben_mark_style'm\]'
        off='\[\e[39m\]'
    fi
    while :; do
        if [[ $rest == '\n'* ]]; then
            lead+='\n'
            rest=${rest:2}
        elif [[ $rest == $'\n'* ]]; then
            lead+=$'\n'
            rest=${rest:1}
        else
            break
        fi
    done
    for old in "$on$beta$off " "$on-B$off "; do
        if [[ $rest == "$old"* ]]; then
            rest=${rest#"$old"}
            break
        fi
    done
    PS1=$lead$on$symbol$off' '$rest
}

__ben_start() {
    local -
    set +x
    printf '\033]7777;token=%s;start\007' "$__ben_session_token"
}

# The activation handoff to Ben, for Alt+M; the AI shortcut's handler below uses the same
# handshake. For activation n, the handler:
#   1. sends `activate;id=n`;
#   2. waits for Ben's answer in the pipe, `<token> focus n` or `<token> decline n`,
#      skipping any other line, such as an answer that came too late for an earlier one;
#   3. on `focus`, sends `focused;id=n` if no input is queued behind the key, and otherwise,
#      or with no answer in time, `declined;id=n`. `focused` ends with `;at-end` when the
#      cursor is at the end of the line, so Ben knows nothing of the line is below it.
# It always sends exactly one of the two, then returns. Ben holds every key typed after the
# activation key, so with an empty queue the key reported here is the last one bash has.
# That `read -t 0` sees the terminal's queue inside a `bind -x` handler was observed on bash
# 5.2.21; it is not documented.
__ben_activations=0
__ben_answer_timeout=0.5

# Waits for Ben's answer to activation $1 and sets the caller's local variable answer to
# `focus` or `decline`, or to nothing if no answer came in time. Other lines in the pipe
# are skipped.
__ben_await_answer() {
    local token kind request rest
    answer=
    while read -r -t "$__ben_answer_timeout" -u "$__ben_command_fd" \
        token kind request rest; do
        if __ben_is_authentic "$token" && [[ $request == "$1" ]] &&
            [[ $kind == focus || $kind == decline ]]; then
            answer=$kind
            return
        fi
    done
}

__ben_activate() {
    local -
    set +x
    local id=$(( ++__ben_activations )) answer result=declined end=
    # Both count characters of the active locale.
    if (( READLINE_POINT >= ${#READLINE_LINE} )); then
        end=';at-end'
    fi
    printf '\033]7777;token=%s;activate;id=%s\007' "$__ben_session_token" "$id"
    __ben_await_answer "$id"
    if [[ $answer == focus ]] && ! read -t 0; then
        result=focused
    else
        end=
    fi
    printf '\033]7777;token=%s;%s;id=%s%s\007' "$__ben_session_token" "$result" "$id" "$end"
}

# The AI shortcut's handler (D-37), bound to Ben's private sequence `\C-x\C-f`, which Ben
# forwards in place of the key.
#
# First the toggle (SUG-10, D-43). If the line is exactly the suggestion the shortcut last
# left there, it is replaced by the question; if it is exactly that question, by the
# suggestion again. This shell holds both, so nothing is asked of the provider, and the
# line itself decides: an edit of either, by any means, ends the toggle. The handler then
# sends `toggled;id=n;shown=<question|command>`, which ends Ben's hold, and returns; nothing
# is run. The suggestion is the one placed last, so after cycling (SUG-4) the toggle brings
# back the one selected, not the first.
#
# Otherwise the question and the suggestion are forgotten, and the line is a new request.
# The handshake is the activation key's, except that `focused` carries the line, as a line
# message does: `focused;id=n;line=<hex>;point=<n>`, where point is the cursor's byte
# offset. The handler then moves the cursor to the end of the line, so the row below the
# prompt is free, and returns; the line itself is never changed, and nothing is run. A line
# too long for a message is declined, and stays.
#
# The key itself is bound to the handler too, as a safety net: it reaches bash only when
# Ben did not recognize it. A toggle needs nothing from Ben; a request is declined, as Ben
# holds nothing.
__ben_ask() {
    local -
    # Automatic export (set -a) would export what is assigned here.
    set +x +a
    local id=$(( ++__ben_activations )) answer hex point
    if [[ $__ben_shown == command && $READLINE_LINE == "$__ben_suggestion" ]]; then
        READLINE_LINE=$__ben_question
        __ben_shown=question
    elif [[ $__ben_shown == question && $READLINE_LINE == "$__ben_question" ]]; then
        READLINE_LINE=$__ben_suggestion
        __ben_shown=command
    else
        __ben_shown=
    fi
    if [[ -n $__ben_shown ]]; then
        # At the end, in characters of the active locale, as READLINE_POINT counts.
        READLINE_POINT=${#READLINE_LINE}
        printf '\033]7777;token=%s;toggled;id=%s;shown=%s\007' "$__ben_session_token" "$id" "$__ben_shown"
        return
    fi
    __ben_question= __ben_suggestion=
    printf '\033]7777;token=%s;activate;id=%s\007' "$__ben_session_token" "$id"
    __ben_await_answer "$id"
    if [[ $answer == focus ]] && ! read -t 0 && __ben_encode_line; then
        READLINE_POINT=${#READLINE_LINE}
        printf '\033]7777;token=%s;focused;id=%s;line=%s;point=%s\007' \
            "$__ben_session_token" "$id" "$hex" "$point"
    else
        printf '\033]7777;token=%s;declined;id=%s\007' "$__ben_session_token" "$id"
    fi
}

# Binds the AI shortcut and Ben's private sequence to the ask handler, in every keymap, but
# only if no keymap has a binding of the user's own for either. A binding of the key to `set-mark`, `character-search`
# or `self-insert` is not counted as the user's: those are readline's defaults for the
# supported keys (Ctrl+Space and Ctrl+] in emacs, Ctrl+] and Ctrl+^ in vi-insert; the
# function keys have none). Otherwise nothing is bound, the user's
# bindings stay, and the script says so once and tells Ben. Once bound, tells Ben, which
# translates the key only when it has been told.
__ben_install_ask() {
    local keymap bound line key=$__ben_ai_shortcut name=$__ben_ai_shortcut_name
    [[ -n $key ]] || return
    for keymap in emacs vi-insert vi-command; do
        bound=$( { bind -m "$keymap" -p; bind -m "$keymap" -s
            bind -m "$keymap" -X; } 2>/dev/null |
            grep -F -e "\"$key\"" -e '"\C-x\C-f"')
        while IFS= read -r line; do
            case $line in
                '' | "\"$key\": set-mark" | "\"$key\": character-search" | "\"$key\": self-insert") ;;
                *)
                    printf '%s\n' "ben: the AI shortcut $name is unavailable: your Bash configuration" \
                        "binds $key or \\C-x\\C-f, which it needs. Your bindings are kept. The" \
                        'ai-shortcut setting can choose another key.' >&2
                    local -
                    set +x
                    printf '\033]7777;token=%s;ask-conflict\007' "$__ben_session_token"
                    return
                    ;;
            esac
        done <<< "$bound"
    done
    for keymap in emacs vi-insert vi-command; do
        bind -m "$keymap" -x '"\C-x\C-f": __ben_ask'
        bind -m "$keymap" -x "\"$key\": __ben_ask"
    done
    local -
    set +x
    printf '\033]7777;token=%s;ask-available\007' "$__ben_session_token"
}

# Binds Alt+M (`\em`), which opens Ben's model dialog, in every keymap, but only if no
# keymap has a binding of the user's own for it; readline has none by default. It uses the
# activation handoff. Once bound, tells Ben, which holds input after the key only when it
# has been told.
__ben_install_model_key() {
    local keymap bound
    for keymap in emacs vi-insert vi-command; do
        bound=$( { bind -m "$keymap" -p; bind -m "$keymap" -s
            bind -m "$keymap" -X; } 2>/dev/null | grep -F '"\em"')
        [[ -z $bound ]] || return
    done
    for keymap in emacs vi-insert vi-command; do
        bind -m "$keymap" -x '"\em": __ben_activate'
    done
    local -
    set +x
    printf '\033]7777;token=%s;model-activation-available\007' "$__ben_session_token"
}

# Appends Ben's hooks after the user's, so their PROMPT_COMMAND runs first, in its own
# order, and sees the real $?. Bash restores $? after PROMPT_COMMAND, so PS1 sees it too.
# An array PROMPT_COMMAND (run element by element since bash 5.1) gets a new element. A
# scalar is joined with a newline, not ";", because a value ending in ";" would become
# ";;", a syntax error. PS0 holds only a function call, never the token itself.
#
# Users often export PROMPT_COMMAND, and `set -a` exports PS0, so a nested bash can inherit
# these hooks without Ben's functions. Each hook therefore runs only if its function is
# defined (`declare -F` is a builtin), and does nothing in a nested shell.
__ben_install_hooks() {
    local prompt_hook='declare -F __ben_prompt >/dev/null && __ben_prompt'
    if [[ $(declare -p PROMPT_COMMAND 2>/dev/null) == "declare -a"* ]] &&
        (( BASH_VERSINFO[0] > 5 || (BASH_VERSINFO[0] == 5 && BASH_VERSINFO[1] >= 1) )); then
        PROMPT_COMMAND+=("$prompt_hook")
    else
        PROMPT_COMMAND=${PROMPT_COMMAND:+$PROMPT_COMMAND$'\n'}$prompt_hook
    fi
    PS0=${PS0-}'$(declare -F __ben_start >/dev/null && __ben_start)'
}

# Automatic export (set -a) exports functions and variables as they are defined. Nothing of
# Ben's is for other programs.
export -n __ben_max_line_bytes __ben_command_fd __ben_command_fifo __ben_activations \
    __ben_answer_timeout __ben_question __ben_suggestion __ben_shown __ben_last_place
export -nf __ben_read_latest_command __ben_is_authentic __ben_encode_line __ben_print_line \
    __ben_send_line __ben_replace_line __ben_prompt __ben_mark_prompt __ben_start \
    __ben_install_hooks __ben_await_answer __ben_activate __ben_install_model_key __ben_ask __ben_install_ask __ben_place __ben_decode_hex \
    __ben_now_microseconds

# Bound in every keymap: `bind -x` without `-m` binds only the current one, so users of vi
# mode would lose the keys in command mode, or after switching modes.
if [ -n "${__ben_command_fd-}" ]; then
    for __ben_keymap in emacs vi-insert vi-command; do
        bind -m "$__ben_keymap" -x '"\C-x\C-a": __ben_send_line'
        bind -m "$__ben_keymap" -x '"\C-x\C-b": __ben_replace_line'
    done
    unset __ben_keymap
    __ben_install_hooks
    __ben_install_model_key
    __ben_install_ask
fi
unset -f __ben_install_hooks __ben_install_model_key __ben_install_ask
unset __ben_ai_shortcut __ben_ai_shortcut_name
