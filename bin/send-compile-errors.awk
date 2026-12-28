# Reads what sacomp printed for a failed build, and writes an @error_raised event for each
# error in main.sa, in the order sacomp reported them.
# kind is syntax or compile, set with -v. sacomp stops at the first syntax error, so a
# syntax error comes alone.
# If no error names a line of main.sa, it writes one error with no line.

function escape(s) {
    gsub(/\\/, "\\\\", s)
    gsub(/\t/, "\\t", s)
    gsub(/\r/, "\\r", s)
    return s
}

# sacomp counts a tab as reaching the next multiple of 8, and points at the end of a word
# or string, or at the space before the next token. This finds the character's own column,
# and the column where its word or string starts.
function columns(line_number, column,    text, i, visual, c, start) {
    text = source[line_number]
    visual = 0
    for (i = 1; i <= length(text); i++) {
        c = substr(text, i, 1)
        visual = (c == "\t") ? (int(visual / 8) + 1) * 8 : visual + 1
        if (visual >= column)
            break
    }
    if (i > length(text)) {
        start_column = column
        end_column = column
        return
    }
    c = substr(text, i, 1)
    if (c == " " || c == "\t") {
        while (i < length(text) && substr(text, i, 1) ~ /[ \t]/)
            i++
        start_column = i
        end_column = i
    } else if (c ~ /[A-Za-z0-9_!]/) {
        start = i
        while (start > 1 && substr(text, start - 1, 1) ~ /[A-Za-z0-9_!]/)
            start--
        start_column = start
        end_column = i
    } else if (c == "\"") {
        start = i - 1
        while (start > 1 && substr(text, start, 1) != "\"")
            start--
        start_column = start
        end_column = i
    } else {
        start_column = i
        end_column = i
    }
}

FNR == NR {
    source[FNR] = $0
    next
}

# sacomp writes an error as "main.sa:4:26: MAIN::main:String literals are not subtypes of INT."
# The routine it was in comes before the message.
match($0, /^main\.sa:[0-9]+:[0-9]+: /) {
    split($0, parts, ":")
    line = parts[2] + 0
    message = substr($0, RLENGTH + 1)
    if (match(message, /^[A-Z][A-Z0-9_{},$ ]*::[a-z][A-Za-z0-9_!]*(\([^)]*\))?(:[A-Z$][A-Z0-9_{},$ ]*)?:/))
        message = substr(message, RLENGTH + 1)
    columns(line, parts[3] + 0)
    print "@error_raised\t" kind "\t" line "\t\t" escape(message) "\tfile\tmain.sa\tstart_column\t" start_column "\tend_line\t" line "\tend_column\t" end_column "\traw\t" escape($0)
    count++
    if (kind == "syntax")
        exit
    next
}

error_line == "" && /[Ee]rror/ { error_line = $0 }
other == "" && /[A-Za-z]/ { other = $0 }

END {
    if (count > 0)
        exit
    if (error_line != "")
        other = error_line
    if (other != "")
        print "@error_raised\t" kind "\t\t\t" escape(other) "\traw\t" escape(other)
}
