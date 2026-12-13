#compdef ura

_ura() {
  local -a commands
  commands=(
    'eval:Evaluate JavaScript'
    'cmd:Query or control the compositor'
    'watch:Stream compositor events'
    'script:Manage the script engine'
    'reload:Reload scripts'
    'types:Write ura.d.ts and jsconfig.json'
    'init:Write init.js, ura.d.ts, and jsconfig.json'
    'status:Show compositor and script status'
    'plugin:Manage extension packages'
    'completions:Write shell completion script'
    'help:Show help'
  )
  _arguments -s \
    {-v,--version}'[Show version information]' \
    {-h,--help}'[Print help message]' \
    '--socket[Override IPC socket path]:path:_files' \
    '1:command:->command' \
    '*::args:->args'
  case "$state" in
    command) _describe 'command' commands ;;
    args)
      case "${words[1]}" in
        cmd) local -a registered; registered=(${(f)"$(ura cmd --list 2>/dev/null)"}); _values 'registered command' $registered --json --list ;;
        script) _values 'script action' status cancel reload ;;
        plugin) _values 'plugin action' list install upgrade remove init ;;
        help) _values 'subcommand' eval cmd watch script reload types init status plugin completions help ;;
        completions) _values 'shell' zsh bash fish ;;
      esac
      ;;
  esac
}
_ura "$@"
