# POSIX.1-2024 and strict POSIX edge cases where dash differs.

# read -d with custom delimiter
printf 'one:two:three' | {
    read -d : a; echo "[$a] $?"
    read -d : b; echo "[$b] $?"
    read -d : c; echo "[$c] $?"
}

# read -d '' (NUL-delimited records)
printf 'alpha\0beta gamma\0' | {
    IFS= read -r -d '' x; echo "[$x] $?"
    IFS= read -r -d '' y; echo "[$y] $?"
    IFS= read -r -d '' z; echo "[$z] $?"
}

# read -d with backslash escaping the delimiter
printf 'a\:b:c:' | {
    read -d : x; echo "[$x] $?"
    read -d : y; echo "[$y] $?"
}

# case ;& fallthrough
for v in a b c d; do
    out=""
    case $v in
        a) out="${out}1" ;&
        b) out="${out}2" ;&
        c) out="${out}3" ;;
        *) out="${out}4" ;;
    esac
    echo "$v:$out"
done

# cd -L rejects non-existent component before ..
cd nonexistent_dir/.. 2>/dev/null; echo "cd-bad-dotdot $?"

# umask multi-op + permcopy (u=rw-w -> r, g=u -> r, o= -> none => mask 0337)
(
    umask 0022
    umask u=rw-w,g=u,o=
    umask
)

# bracket collating element [.c.] and equivalence class [=c=]
case b in [[.a.]-[.c.]]) echo "col-range-ok" ;; esac
case a in [[=a=]]) echo "equiv-ok" ;; esac
case x in [[=a=]]) echo "equiv-bad" ;; *) echo "equiv-no" ;; esac
