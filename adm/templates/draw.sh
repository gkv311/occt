#!/bin/bash

command -v realpath > /dev/null || { echo "Error: realpath command not found"; }
aDrawShPath=$(dirname -- "$(realpath -- "${BASH_SOURCE[0]}")")

# split arguments between env.sh and DRAWEXE
anEnvArgs=()
while [ "$#" -gt 0 ]
do
  case "$1" in
    r|release|d|debug|i|relwithdeb|cbp|xcd|xcode)
      anEnvArgs+=("$1")
      shift
      ;;
    *)
      break;
      ;;
  esac
done
anExeArgs=("$@")

# clear the positional arguments
set --
source "${aDrawShPath}/env.sh" "${anEnvArgs[@]}"

echo 'Hint: use "pload ALL" command to load standard commands'
DRAWEXE "${anExeArgs[@]}"
