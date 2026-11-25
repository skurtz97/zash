* tiny31.s: exit 0 with no Language Environment and no C library, so the
* 31-bit start-up cost of bare metal can be measured on its own.
TINY31   CSECT
TINY31   AMODE 31
TINY31   RMODE 31
         SR    15,15              return code 0
         SVC   3                  EXIT
         END   TINY31
