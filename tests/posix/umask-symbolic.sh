# POSIX umask: octal and symbolic modes, umask -S output, and
# incremental +/-/= updates.
umask 022
umask -S
umask 077
umask -S
umask u=rwx,g=rx,o=
umask -S
umask g+w,o+r
umask -S
umask g-wx,o-r
umask -S
umask 022
umask
