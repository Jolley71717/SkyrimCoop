# lint-threads.awk: the reading half of tools/lint-threads.sh (its header says what is checked and why). Prints
#     file|function|line text|line number|judgement
# for each function's first engine write: judgement is "open", "guarded" or "tagged". W holds the write pattern (the
# environment, so no escape is read twice). Portable awk: no gawk functions, no {n} in a pattern.
BEGIN { W = ENVIRON["LINT_WRITES"]; if (W == "") { print "no pattern" > "/dev/stderr"; exit 2 } }

function strip(s) {  # a line without its strings' text and its comment
	gsub(/\\./, "", s); gsub(/"[^"]*"/, "\"\"", s); sub(/\/\/.*/, "", s); return s
}
function indent(s) { match(s, /^\t*/); return RLENGTH }
function open(at,   h) {
	h = sig; sub(/ : .*/, "", h)
	if (match(h, /[A-Za-z_~][A-Za-z0-9_]*\(/)) name = substr(h, RSTART, RLENGTH - 1); else name = "?"
	inside = 1; depth = at; guarded = 0; tagged = 0
}
function body(code, whole) {
	if (whole ~ /\/\/[ \t]*thread:[ \t]*[^ \t]/) tagged = 1
	if (code ~ /MainThread::((Assert|Allowed|MayWrite|Post)\(|OwnUpdate )|(^|[^A-Za-z0-9_])NoteThread\(/) guarded = 1
	if (code ~ W) say(name, whole)
}
function say(who, whole,   text, how) {
	text = whole; gsub(/^[ \t]+|[ \t]+$/, "", text); gsub(/\|/, "!", text)
	how = guarded ? "guarded" : (tagged ? "tagged" : "open")
	print FILENAME "|" who "|" text "|" FNR "|" how
}
FNR == 1 { inside = 0; sig = ""; before = ""; sigat = 0; tagged = 0; guarded = 0 }
{
	sub(/\r$/, "")
	s = strip($0); at = indent(s); t = s; gsub(/^[\t ]+|[\t ]+$/, "", t)
	if (block) { if (t ~ /\*\//) block = 0; next }
	if (t ~ /^\/\*/ && t !~ /\*\//) { block = 1; next }
	if (inside) {
		if (t == "}" && at == depth) { inside = 0; before = "}"; sig = ""; guarded = 0; tagged = 0 } else body(s, $0)
		next
	}
	if (t == "") next
	if (t == "{" && before ~ /\)(( const)?( override| noexcept| final)*)$|^:|[)}] *$/ && sig ~ /[A-Za-z_~][A-Za-z0-9_]*\(/ &&
		sig !~ /^(if|for|while|switch|namespace|return|class|struct|enum|union)/ && sig !~ /^[^(]*=/) {
		open(at)
	} else if (t ~ /^[A-Za-z_].*\) *(const *)?(override *)?(noexcept *)?\{.*\}$/ && t !~ /^(if|for|while|switch|return|else)/ && t !~ /^[^(]*=/) {
		sig = t; open(at); body(s, $0); inside = 0; guarded = 0; tagged = 0; sig = ""; before = "}"; next
	} else if (s ~ W && t !~ /^(using|static_assert|#|class|struct)/) {
		guarded = 0; tagged = ($0 ~ /\/\/[ \t]*thread:/); say("(outside a function)", $0)  # not lost where the reading of functions fails
	}
	if (at <= sigat || sig == "" || before ~ /[;{}]$|^#|:$/) { sig = t; sigat = at } else sig = sig " " t
	before = t
}
