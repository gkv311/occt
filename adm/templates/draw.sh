#!/bin/bash

aDrawShPath=$(dirname -- "$(realpath -- "${BASH_SOURCE[0]}")")
source "${aDrawShPath}/env.sh" "$1"

echo 'Hint: use "pload ALL" command to load standard commands'
DRAWEXE
