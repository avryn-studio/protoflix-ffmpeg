#!/bin/sh
# Prints, from one of our patches, the C functions it adds from <first> to
# <last> (both included), as they will be compiled: the fuzzing harnesses
# include them, so that they test the patch's own code, not a copy of it.
#
#   sh extract.sh <patch> <first function> [last function]
#
# Fails if the functions are not found, or if the patch's added lines are cut
# by context between them (they must be one block of added lines).
set -eu
P=${1:?usage: extract.sh <patch> <first function> [last function]}
FIRST=${2:?usage: extract.sh <patch> <first function> [last function]}
LAST=${3:-$FIRST}
awk -v first="$FIRST" -v last="$LAST" '
	!on && $0 ~ "^\\+(static )?[a-zA-Z_][a-zA-Z0-9_ *]*[ *]" first "\\(" { on = 1 }
	on {
		if (substr($0, 1, 1) != "+") { print "extract.sh : bloc coupé avant la fin de " last > "/dev/stderr"; bad = 1; exit 1 }
		line = substr($0, 2)
		print line
		if ($0 ~ "^\\+(static )?[a-zA-Z_][a-zA-Z0-9_ *]*[ *]" last "\\(") inlast = 1
		if (inlast && line == "}") { done = 1; exit 0 }
	}
	END {
		if (bad) exit 1
		if (!done) { print "extract.sh : " first " ... " last " introuvable" > "/dev/stderr"; exit 1 }
	}' "$P"
