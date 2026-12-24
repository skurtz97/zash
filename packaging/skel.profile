# ~/.profile - per-user POSIX login startup file for zash (and other shells).
#
# Sourced by login shells (for example, `zash -l`) after /etc/profile.
# Keep this file strictly POSIX so it works across /bin/sh and zash.

# Add a user-local bin directory when present.
if [ -d "$HOME/.local/bin" ]; then
    case ":$PATH:" in
    *":$HOME/.local/bin:"*) ;;
    *) PATH="$HOME/.local/bin:$PATH" ;;
    esac
    export PATH
fi

# Preferred editor and pager (adjust as desired).
# EDITOR=vi
# PAGER=less
# export EDITOR PAGER

# Interactive startup: leaving ENV unset lets interactive zash source
# /etc/zashrc (or <prefix>/etc/zashrc) and then ~/.zashrc.
# Set ENV='' to disable both, or point ENV at a custom rc file.
# ENV="$HOME/.zashrc"
# export ENV

# On z/OS with zopen, uncomment if /etc/profile does not already source it:
# if [ -r "${ZOPEN_ROOTFS:-/usr/local/zopen}/etc/zopen-config" ]; then
#     . "${ZOPEN_ROOTFS:-/usr/local/zopen}/etc/zopen-config"
# fi
