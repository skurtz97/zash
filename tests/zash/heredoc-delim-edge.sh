# A continuation inside single quotes is kept, so the delimiter still holds a
# newline and no line can end the here-document: it runs to the end of input.
# bash prints the same two lines, with a warning on stderr; dash prints them
# and nothing else.  This is the last construct in the file on purpose:
# nothing after it can run, and the two lines are what an unterminated
# document prints.
cat <<"$(echo 'a\
b')"
tail-one
tail-two
