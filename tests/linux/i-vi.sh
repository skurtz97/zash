# Interactive: the built-in editor in vi mode.
command -v python3 >/dev/null 2>&1 || exit 77
# Keys, redraw and listings belong to the editor: libedit reads its keys
# from ~/.editrc and draws in its own way, so this one is the built-in
# editor's.  tests/linux/i-complete covers the completion both share.
case $("$TSH" -c 'echo "$ZASH_EDITOR"' 2>/dev/null) in
libedit) exit 77 ;;
esac
PS1='$ ' ENV='' HISTFILE='' python3 "$TESTS/tools/ptydrive.py" "$TSH" -o vi <<'END'
send echo hello world\x1b0wcwBYE\x1b\r
expect BYE world
send \x1bk\r
expect BYE world
send echo one two three\x1bbbdw\r
expect one three
send echo one two three\x1b0wD\r
send echo abc\x1b0wiX\x1bA!\x1bIecho \x1b\r
expect echo Xabc!
send echo 12345\x1bhhhx2xrQ\r
expect 1Q
send echo a b\x1b0wyw$p\r
expect a ba 
send echo undo me\x1bddu\r
expect undo me
send echo upper\x1b0w5~\r
expect UPPER
send echo x\x1b/BYE\r\r
expect BYE world
send echo count\x1b03lx\r
expect ech count
send echo comment\x1b#
send echo done\r
expect done
send exit\r
END
