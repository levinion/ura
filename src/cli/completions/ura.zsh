#compdef ura

_ura() {
  local -a commands
  commands=(
    'eval:Evaluate JavaScript'
    'cmd:Query or control the compositor'
    'watch:Stream compositor events'
    'script:Manage the script engine'
    'reload:Reload scripts'
    'repl:Interactive JavaScript REPL'
    'types:Write ura.d.ts and jsconfig.json'
    'plugin:Manage extension packages'
    'completions:Write shell completion script'
    'help:Show help'
  )
  _arguments -s \
    {-v,--version}'[Show version information]' \
    {-h,--help}'[Print help message]' \
    '1:command:->command' \
    '*::args:->args'
  case "$state" in
    command) _describe 'command' commands ;;
    args)
      case "${words[1]}" in
        cmd) _values 'compositor command' ping methods windows focused close focus outputs quit ;;
        script) _values 'script action' status cancel reload ;;
        plugin) _values 'plugin action' list install update remove ;;
      esac
      ;;
  esac
}
_ura "$@"
