# File tags and character sets: the contract

What zash promises about character sets on z/OS, and the test that holds
each promise. Measured on z/OS 3.1, 2026-12-19. [DESIGN.md](../DESIGN.md)
("File tags and automatic conversion") says how it is done.

This document is changed first, then the test, then the code. A test here
is not edited to match what the shell happens to do.

## The rule everything follows from

**Text is right through anything zash opens or creates, for every program,
whatever `_BPXK_AUTOCVT` says.** zash is an ASCII program, so what it
writes is ISO8859-1 (819), as zopen's programs do. An EBCDIC program keeps
its own character set, and the tag says which one a file is in.

Every rule but D is tested four times: with `_BPXK_AUTOCVT` `ON`, `OFF`,
`ALL` and unset.

## Rules

The numbers are the ones the tests print.

### Output: `tests/zos/tag-output.sh`

| | Target of `>`, `>>`, `>\|`, `<>`, `2>`, `exec` | Result |
| --- | --- | --- |
| O1 | new or empty, untagged | tagged as text in the first writer's CCSID: 819 for zash and zopen programs, 1047 for z/OS's own |
| O2 | the same, more than one writer | later writers are converted to the first one's; to 819 if the shell has the file open twice before anybody writes (`>f 2>>f`) |
| O3 | tagged as text | keeps its tag, also when `>` empties it; what is written is converted to it |
| O4 | untagged text | stays untagged; what is added is converted to what is there, ASCII or EBCDIC |
| O5 | binary, tagged so or plainly so | bytes as written |
| O6 | tagged UTF-8 | bytes as written, see "UTF-8" |
| O7 | a device | left alone |
| O8 | created, and nobody wrote to it | tagged 819, as zopen's bash leaves it, so that whoever writes to it later gets it right |

### Input: `tests/zos/tag-input.sh`

| | Source of `<`, `$(<file)`, `exec 4<` | What a program reads |
| --- | --- | --- |
| I1 | tagged as text (819, 1047, 037, ...) | the characters, in its own character set |
| I2 | untagged text | the same, see "Untagged data" |
| I3 | binary | the bytes |
| I4 | tagged UTF-8 | the bytes, see "UTF-8" |
| I5 | any | the file's tag is not changed |

### Files a program opens by name: `tests/zos/tag-exec.sh`

| | |
| --- | --- |
| E1 | converted as `_BPXK_AUTOCVT` says, and with it unset, converted; the same whether zash spawns the program or is replaced by it |

With `_BPXK_AUTOCVT=OFF`, `/bin/cat f` shows an ISO8859-1 file as it is.
`/bin/cat <f` converts it, because zash opens that one.

A spawned program inherits zash's conversion state and one that replaces
zash does not. No callable service carries it over, so zash puts
`_BPXK_AUTOCVT=ON` in the environment of the latter when the variable is
unset.

### Pipes, FIFOs, here-documents

| | | Test |
| --- | --- | --- |
| P1 | every writer's text reaches every reader, through pipes and `$( )` | `tag-pipe.sh` |
| P2 | whichever of the two is quicker | `tag-pipe.sh` |
| P3 | `set +o pipetag` leaves pipes untagged and unconverted | `tag-pipe.sh` |
| F1 | an untagged FIFO is tagged 819 before it is opened, and P1 and P2 hold | `tag-fifo.sh` |
| F2 | a tagged FIFO keeps its tag | `tag-fifo.sh` |
| H1 | here-documents and here-strings of any size | `tag-heredoc.sh` |

### Characters and bytes

| | | Test |
| --- | --- | --- |
| C1 | all 256 values survive 819 to 1047 and back; printable ones are what `iconv` makes them; 1 MB loses nothing | `tag-chars.sh` |
| B1 | binary data goes into a new or a binary file unchanged | `tag-binary.sh` |
| B2 | and through a pipe between two programs of one character set, or to one that turns conversion off for itself (`gzip`) | `tag-binary.sh` |
| B3 | a limit, below | `tag-binary.sh` |

### Scripts and standard streams

| | | Test |
| --- | --- | --- |
| S1 | a script runs whether it is 819, 1047, 037 or UTF-8, untagged ASCII or EBCDIC: named, sourced, executed, as `ENV`, on standard input | `tag-script.sh` |
| S2 | a UTF-8 script is never converted | `tag-script.sh` |
| N1 | an untagged output made by another shell becomes 1047; one that has a tag is left alone | `tag-inherit.sh` |
| N2 | an untagged standard input is not converted, nor changed for the next program | `tag-inherit.sh` |
| N3 | a tagged one is read by its tag | `tag-inherit.sh` |

### `_TAG_REDIR_*`: `tests/zos/tag-vars.sh`

With `_TAG_REDIR_IN`, `_TAG_REDIR_OUT` or `_TAG_REDIR_ERR` set, zash does
what `/bin/sh` documents and no more.

| | |
| --- | --- |
| V1 | `TXT` and `BIN`, in either case, set the text flag of a new file, each for its own stream |
| V2 | a file that is tagged keeps its tag |
| V3 | a prefix lasts for its command, a subshell's for the subshell, an exported one reaches a child; any other value counts as unset |
| V4 | `_TAG_REDIR_IN=BIN` gives the bytes; `TXT` converts by the tag and does nothing to untagged data |
| V5 | `_TAG_REDIR_OUT=TXT` text gets through a pipe |

### Data sets: `tests/zos/tag-dsn.sh`, `tests/zos/dsn-codeset.sh`

A data set has no tag, so its code set cannot be found out. It is IBM-1047
unless `ZASH_DSN_CODESET` names another single-byte EBCDIC one, by name or
CCSID:

```sh
ZASH_DSN_CODESET=IBM-037
```

| | |
| --- | --- |
| D1 | `>` writes the bytes `iconv` would, in IBM-1047, 037, 273, 277, 297, 500 and 1140, to FB, VB and members |
| D2 | `<` reads them back, for zash and for EBCDIC programs |
| D3 | `/bin/cp` and `/bin/mv` of a text file to a data set do the same |
| D4 | `>>` adds to one, whoever writes |

D3 needs help from zash. IBM's `cp` copies an ISO8859-1 file to a data set
without converting it, and says nothing. zash starts `/bin/cp` and
`/bin/mv` with `-O u` and conversion on when the target is a data set. Not
when the command says itself how to treat the data (`-B`, `-X`, `-O`,
`-F bin`, `_BPXK_AUTOCVT=` as a prefix), and not from one data set to
another. A value that is not an EBCDIC code set is refused before anything
is written.

Only a command zash itself starts is helped. `cp` run by `make`, `xargs`
or a `/bin/sh` script is not.

## Untagged data

`mvs_guess_charset()` looks at the first 1024 bytes. Text of one character
set holds control characters when read as the other, so nearly all text is
told apart; what fails both readings is binary, and left alone.
`tests/zos/tag-guess.sh` has the cases.

## UTF-8

UTF-8 is bytes to zash: ASCII is the same in it, and a conversion to
ISO8859-1 would lose the rest. With `_BPXK_AUTOCVT=ALL` the system converts
UTF-8 files itself, between them and ISO8859-1, which is what `ALL` asks
for. zopen's bash gets the same bytes.

## Limits

These are known, and tests hold the ones that can be held.

- Binary data copied through a program of the other character set
  (`gcat x.gz | /bin/cat`) is converted as text. Use the `cat` that matches.
  `_TAG_REDIR_OUT=BIN` does not help dependably: in 12 runs of zopen's
  `cat` into IBM's, 4 to 9 were right, under `/bin/sh` as under zash.
- `gzip -c x >x.gz` leaves a text tag, because the shell cannot know what
  the program will write. `/bin/cat x.gz` then converts it. `chtag -b x.gz`
  puts that right.
- `gcat x.gz >f`, where `f` exists and is tagged IBM-1047, is converted
  (O3). Remove `f` first.
- After `: >f`, `f` is tagged 819, and `/bin/cat x.gz >>f` is converted
  (O3, O8). zopen's bash does the same.
- zoslib converts an untagged standard input for itself, also when it is
  binary.
- A program outside zash that writes EBCDIC to a FIFO with conversion off
  does so in spite of the FIFO's tag.
- Text an EBCDIC program writes to a file tagged UTF-8 is not converted,
  except under `_BPXK_AUTOCVT=ALL`.

## Changing this

1. Find the rule, or write the new one here.
2. Add the case to the test that names the rule. `tests/tools/taglib.sh`
   has writers, readers and files with known bytes. Expected values come
   from this document, octal bytes or an IBM utility.
3. Check that the case fails without the change.
4. Run `lua build.lua check`. The check count in the `.exp` file goes up.

Run one suite at a time: two reach the user's limit of processes, and the
failures look like character set bugs.
