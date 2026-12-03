# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
#
# Prints one LM_TEST_ENTRY(name) line for every LM_TEST(name) that starts a
# line of the input files. The runner includes the output as its test table.
# Any other line that looks like a test definition (indented, or with
# spaces around the name) is an error, so a test cannot be silently left
# out of the table.

match($0, /^LM_TEST\([A-Za-z0-9_]+\)/) {
	print "LM_TEST_ENTRY(" substr($0, 9, RLENGTH - 9) ")"
	next
}

/^[ \t]*LM_TEST[ \t]*\(/ {
	printf "%s:%d: write a test as LM_TEST(name) at the start of a line\n", \
	    FILENAME, FNR > "/dev/stderr"
	bad = 1
}

END {
	exit bad
}
