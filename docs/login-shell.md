# zash as a z/OS login shell

Two ways to log in to zash on z/OS, and why only one of them is the
whole thing. Written 2026-12-12.

## A profile that switches shells

Some sites' `/etc/profile` reads a file such as `~/.loginshell` and,
for an interactive login, `exec`s the shell named there with `-l`. It
is safe -- if the shell is missing the profile stays in `/bin/sh` and
says so -- but the switch happens part-way through a login, and only
an interactive one:

- sshd, or `OMVS` from TSO, starts the RACF shell (`/bin/sh`). It runs
  the first half of `/etc/profile`, then replaces itself with
  `zash -l`. Two shells start where one would do.
- With no terminal there is no switch. `ssh host 'command'`, sftp, scp,
  Zowe's ssh commands, VS Code Remote and BPXBATCH `SH` all run under
  `/bin/sh`.
- Whatever asks the system for the user's shell (`su`, cron and `at`,
  ISHELL, anything that reads the account entry instead of `$SHELL`)
  gets `/bin/sh`.
- zash is started as `zash -l`, not as a login process whose name
  begins with `-`, so `$0` and `ps` show the difference.

## The RACF OMVS segment

From the very start, every time:

```
ALTUSER userid OMVS(PROGRAM('/usr/local/zopen/usr/local/bin/zash'))
LU userid OMVS NORACF
```

The path is zopen's link to the active zash, so an upgrade or
`zopen alt` changes the login shell without touching RACF. The quotes
keep it in lower case, which matters. It takes effect at the next
login. Changing your own segment needs RACF SPECIAL or UPDATE to
`USER.OMVS.PROGRAM` in the `FIELD` class.

Before logging out of the session that made the change:

1. Remove the profile switch (`~/.loginshell`), or name zash in it.
2. From a second session, check what now runs `zash -c`: `ssh host
   'echo ok'`, an sftp session, a Zowe ssh command. Every one of them
   is now a test of zash as `/bin/sh`.
3. Know the way back. TSO logon does not use the OMVS program:

   ```
   ALTUSER userid OMVS(PROGRAM('/bin/sh'))
   ```

`/etc/profile` is read by zash as a login shell, so it has to be
POSIX; one written for the IBM shell (ksh88) and checked with
`shellcheck -s sh` runs unchanged.
