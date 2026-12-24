# Scripts that must be refused: status not 0, a message, and no output.
# From NetBSD: tests/bin/sh/t_redir.sh 1.14 and t_syntax.sh 1.13, the
# parts of their cases that our own tests did not cover.
# Changed: `reject` stands for their atf_check, and a failure is printed.
#
# Copyright (c) 2016 The NetBSD Foundation, Inc.
# Copyright (c) 2017 The NetBSD Foundation, Inc.
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions
# are met:
# 1. Redistributions of source code must retain the above copyright
#    notice, this list of conditions and the following disclaimer.
# 2. Redistributions in binary form must reproduce the above copyright
#    notice, this list of conditions and the following disclaimer in the
#    documentation and/or other materials provided with the distribution.
#
# THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
# ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
# TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
# PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
# BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
# CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
# SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
# INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
# CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
# ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
# POSSIBILITY OF SUCH DAMAGE.

nl='
'

reject() {
	out=$($TSH -c "$1" 2>err)
	status=$?
	[ "$status" -ne 0 ] && [ -z "$out" ] && [ -s err ] ||
		echo "not refused (status $status): $1"
}

# t_redir: incorrect_redirections
reject 'echo foo>'
reject 'read foo<'
reject 'echo foo<>'
reject 'echo x > '"$nl"
reject 'read x < '"$nl"
reject 'echo x <> '"$nl"
reject 'echo x >< anything'
reject 'echo x >>< anything'
reject 'echo x >|< anything'
reject 'echo x > ; read x < /dev/null || echo bad'
reject 'read x < & echo y > /dev/null; wait && echo bad'

# t_syntax: g_variable_syntax
# don't test '.' in var names, some shells permit that (in ${} anyway)
# this test also cannot check for embedded - + ? = : % or #
for vname in ,x -p +h :def 0_1 'x*x' '()' '"' "'" 'a b c' '?!' ';'
do
	reject "echo \${${vname}}"
done

for vname in ,x -p +h :def 0_1 'x*x' '()' '"' "'" 'a b c' x,y,z '?!' \
    ';' a-b a+b 'a?b' 'a:b' 'a%b' 'a#b' 0 1 99 @ '*' '!' '?'
do
	# failure modes will differ, but they should all fail somehow
	reject "${vname}="
done

# t_syntax: i_pipelines
# but the command cannot be empty, or a reserved word used improperly
base='printf "%s\n" foo'; cmd="${base}"
for pipe in '' do done then else fi esac
do
	reject "${base} | ${pipe}"

	reject "${pipe} | ${base}"

	reject "${cmd} | ${pipe}"

	cmd="${cmd} | ${pipe}"
done

# t_syntax: j_and_or_lists
reject 'true &&'
reject '&& true'
reject '|| true'
reject 'true ||'
reject 'true || && false'
reject 'false || && true'

# t_syntax: z_PR_52426
# Absoluely anything was permitted as a pattern of a case
# statement, any token (except 'esac') would serve
# What follows are a few "pretty" examples that were accepted.
# The first is the example from the PR

# Note we use only ;; type case lists, ;& should do the same, but
# only for shells that support it, we do not want the shell to
# object to any of these just because it does not support ;&

reject 'case x in <|() ;; esac'

reject 'case x in ((|)) ;; esac'
reject 'case x in _|() ;; esac'
reject 'case x in ()|() ;; esac'
reject 'case x in -|;) ;; esac'
reject 'case x in (;|-) ;; esac'
reject 'case x in ;;|;) ;; esac'
reject 'case x in (|| | ||) ;; esac'
reject 'case x in (<<|>>) ;; esac'
reject 'case x in (&&|&) ;; (|||>&) ;; &) esac'
reject 'case x in (>||<) ;; esac'
reject 'case x in( || | || | || | || | || );; esac'
reject 'case x in (||| ||| ||| ||| ||) ;; esac'
reject 'case x in <> |          
	) ;; esac'
