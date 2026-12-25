_nirimapctl() {
    local cur="${COMP_WORDS[COMP_CWORD]}"
    local commands="toggle open pin close status reload reset config help -h --help"

    if [[ ${COMP_CWORD} -eq 1 ]]; then
        COMPREPLY=( $(compgen -W "${commands}" -- "${cur}") )
    fi
}

complete -F _nirimapctl nirimapctl
