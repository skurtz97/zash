# Long options are recognized only as the first argument, before shell
# options.  -h and -v stay shell options (trackall and verbose).
"$TSH" --version | sed 's/^zash .*/zash VERSION/'
"$TSH" --usage | sed 's/^usage: [^ ]* \[-.*/usage: zash/'
"$TSH" --help | sed -n 's/^options:.*/options:/p'
