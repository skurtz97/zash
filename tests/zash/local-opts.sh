# local - saves and restores shell options on function exit.
case $- in *f*) echo "init-f" ;; *) echo "init-nof" ;; esac

f_noglob() {
    local -
    set -f
    case $- in *f*) echo "in-f" ;; *) echo "in-nof" ;; esac
}
f_noglob
case $- in *f*) echo "after-f" ;; *) echo "after-nof" ;; esac

# Nested local - preserves outer function's options separately from global.
outer() {
    local -
    set -f
    inner() {
        local -
        set +f -u
        case $- in *f*) echo "inner-f" ;; *) echo "inner-nof" ;; esac
        case $- in *u*) echo "inner-u" ;; *) echo "inner-nou" ;; esac
    }
    inner
    case $- in *f*) echo "outer-f" ;; *) echo "outer-nof" ;; esac
    case $- in *u*) echo "outer-u" ;; *) echo "outer-nou" ;; esac
}
outer
case $- in *f*) echo "global-f" ;; *) echo "global-nof" ;; esac
case $- in *u*) echo "global-u" ;; *) echo "global-nou" ;; esac

# Early return still restores local -.
early() {
    local -
    set -f
    return 7
}
early
rc=$?
case $- in *f*) echo "early-f:$rc" ;; *) echo "early-nof:$rc" ;; esac

# Invalid variable name in local returns 1.
bad_local() {
    local 123bad 2>/dev/null
    echo "bad=$?"
}
bad_local
