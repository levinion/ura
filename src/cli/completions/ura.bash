_ura_complete() {
  local cur prev
  cur="${COMP_WORDS[COMP_CWORD]}"
  prev="${COMP_WORDS[COMP_CWORD-1]}"
  if [[ $COMP_CWORD -eq 1 ]]; then
    COMPREPLY=($(compgen -W "eval cmd watch script reload types init status plugin completions help" -- "$cur"))
    return
  fi
  case "${COMP_WORDS[1]}" in
    cmd) local registered; registered="$(ura cmd --list 2>/dev/null)"; COMPREPLY=($(compgen -W "--json --list $registered" -- "$cur")) ;;
    script) COMPREPLY=($(compgen -W "status cancel reload" -- "$cur")) ;;
    plugin) COMPREPLY=($(compgen -W "list install upgrade remove init" -- "$cur")) ;;
    help) COMPREPLY=($(compgen -W "eval cmd watch script reload types init status plugin completions help" -- "$cur")) ;;
    completions) COMPREPLY=($(compgen -W "zsh bash fish" -- "$cur")) ;;
  esac
}
complete -F _ura_complete ura
