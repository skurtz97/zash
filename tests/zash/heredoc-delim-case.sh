# A `case` pattern's `)` inside a `$(...)` delimiter ends the substitution
# here, and the rest of the line is then a syntax error.  No reference shell
# agrees: bash builds such a delimiter from the parsed command, which prints
# it across several lines so that no line can end it either, and dash and ksh
# reject the construct.
#
# zash's answer is recorded here so that a change to it is visible.
cat <<$(case x in a) ;; esac)
body
$(case x in a) ;; esac)
echo "not reached"