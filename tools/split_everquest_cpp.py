#!/usr/bin/env python3
# Splits src/EverQuest.cpp into files by subject, moving whole top-level definitions VERBATIM (a function with the comments above it, a file-private
# type or variable), in their original order, by the map beside this script (EverQuestSplitMap.txt: a "[File.cpp] subject" line, then one name per
# line).  Why: EverQuest.cpp reached MSVC's limit on sections per object file (error C1128; /bigobj is set for Debug builds only).
#
#   python tools/split_everquest_cpp.py --check     report what would move and verify, write nothing
#   python tools/split_everquest_cpp.py             do it
#
# It is deterministic and can be run again: a definition named in the map moves, anything else stays in EverQuest.cpp (so code another branch added
# stays there until the map names it); a target file that exists gets the moved definitions appended, a new one starts with EverQuest.cpp's own
# license text and include lines.  To take the split on a branch that still has the unsplit file (tried; see E:/MW/SHARED.md section 7):
#   1. merge the commit that added this script (an ordinary merge, in the unsplit file);
#   2. run this script and commit the result;
#   3. git merge -s ours <the split commit>   (it records the split as merged and keeps your tree: that commit holds nothing but the split).
# Do not split first and merge afterwards: files made separately on two branches have no common ancestor.
#
# It refuses (and writes nothing) when a file-private name (a static function or variable, a type defined in the .cpp) would end up in a different
# file from one of its users: move the users together in the map, or declare the helper in EverQuest.h first.
import io, os, re, sys

BS = chr(92); CR = chr(13); NL = chr(10)

def scan(s):
    """Top-level chunks of C++ text: (start, end, kind), contiguous and covering all of it.  kind: 'pp' a preprocessor line, 'block' a definition
    that ends with its closing brace at depth 0, 'decl' a statement that ends with ';' at depth 0, 'text' anything left (comments, blank lines)."""
    n = len(s); i = 0; depth = 0; chunks = []; start = 0
    def at_line_start(pos):
        j = pos - 1
        while j >= 0 and s[j] in ' \t': j -= 1
        return j < 0 or s[j] == NL
    while i < n:
        c = s[i]
        if c == '/' and i + 1 < n and s[i + 1] == '/':
            j = s.find(NL, i); i = n if j < 0 else j; continue
        if c == '/' and i + 1 < n and s[i + 1] == '*':
            j = s.find('*/', i + 2); i = n if j < 0 else j + 2; continue
        if c == '"':
            if i > 0 and s[i - 1] == 'R':
                m = re.match(r'"([^()\s]*)\(', s[i:i + 20])
                if m:
                    end = ')' + m.group(1) + '"'
                    j = s.find(end, i); i = n if j < 0 else j + len(end); continue
            i += 1
            while i < n and s[i] != '"':
                if s[i] == BS: i += 1
                i += 1
            i += 1; continue
        if c == "'":
            i += 1
            while i < n and s[i] != "'":
                if s[i] == BS: i += 1
                i += 1
            i += 1; continue
        if c == '#' and at_line_start(i):
            j = i
            while True:
                k = s.find(NL, j)
                if k < 0: k = n - 1; break
                back = k - 1
                if back >= 0 and s[back] == CR: back -= 1
                if back >= 0 and s[back] == BS: j = k + 1; continue
                break
            if depth == 0:
                chunks.append((start, k + 1, 'pp')); start = k + 1
            i = k + 1; continue
        if c == '{': depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0:
                j = i + 1
                while j < n and s[j] in ' \t': j += 1
                if j < n and s[j] == ';': j += 1
                k = s.find(NL, j); k = n if k < 0 else k + 1
                rest = s[j:k].strip()
                if rest == '' or rest.startswith('//'):
                    chunks.append((start, k, 'block')); start = k; i = k; continue
        elif c == ';' and depth == 0:
            k = s.find(NL, i); k = n if k < 0 else k + 1
            chunks.append((start, k, 'decl')); start = k; i = k; continue
        i += 1
    if start < n: chunks.append((start, n, 'text'))
    if depth != 0: raise SystemExit('unbalanced braces: depth %d at the end' % depth)
    return chunks

def strip_comments(text):
    text = re.sub(r'//[^\n]*', '', text)
    return re.sub(r'/\*.*?\*/', '', text, flags=re.S)

def describe(kind, text):
    """(key, is_private, private_name) of a chunk.  key is what the map names: a function's qualified name, else the identifier defined."""
    code = strip_comments(text)
    if kind == 'pp' or kind == 'text':
        return None, False, None
    head = code.split('{', 1)[0] if kind == 'block' else code
    words = head.split()
    is_static = 'static' in words[:3]
    m = re.match(r'\s*(?:static\s+)?(?:class|struct|enum(?:\s+class)?|union)\s+(\w+)', head)
    if kind == 'block' and m and '(' not in head:
        return m.group(1), True, m.group(1)                         # a type defined in the .cpp is file-private
    if kind == 'block' and re.search(r'=\s*$', head.strip()) and '(' not in head.split('=')[0]:
        m = re.search(r'(\w+)\s*(?:\[[^\]]*\])?\s*=\s*$', head.strip())
        name = m.group(1) if m else None
        return name, is_static, name                                # an initialised array or struct
    if kind == 'block':
        m = re.search(r'([A-Za-z_~][\w:~]*)\s*\(', head)
        if not m: return None, False, None
        name = m.group(1)
        return name, is_static and '::' not in name, name if (is_static and '::' not in name) else None
    # decl
    if re.match(r'\s*using\b', head): return None, False, None
    m = re.search(r'([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?\s*(=|;|\()', head)
    name = m.group(1) if m else None
    return name, is_static, name if is_static else None

def read_map(path):
    targets = {}; subjects = {}; order = []; current = None
    for raw in io.open(path, encoding='utf-8'):
        line = raw.strip()
        if not line or line.startswith('#'): continue
        m = re.match(r'\[([\w.]+)\]\s*(.*)$', line)
        if m:
            current = m.group(1); subjects[current] = m.group(2).strip()
            if current not in order: order.append(current)
            continue
        if current is None: raise SystemExit('the map names "%s" before any [File.cpp] line' % line)
        if line in targets and targets[line] != current:
            raise SystemExit('the map names "%s" for both %s and %s' % (line, targets[line], current))
        targets[line] = current
    return targets, subjects, order

def main():
    here = os.path.dirname(os.path.abspath(__file__))
    src_dir = os.path.join(here, '..', 'src')
    check = '--check' in sys.argv[1:]
    for a in sys.argv[1:]:
        if a.startswith('--src='): src_dir = a[6:]
    main_path = os.path.join(src_dir, 'EverQuest.cpp')
    s = io.open(main_path, encoding='utf-8', newline='').read()
    eol = CR + NL if CR + NL in s else NL
    targets, subjects, order = read_map(os.path.join(here, 'EverQuestSplitMap.txt'))
    chunks = scan(s)
    assert chunks[0][0] == 0 and chunks[-1][1] == len(s) and all(chunks[i][1] == chunks[i + 1][0] for i in range(len(chunks) - 1))

    # The preamble: everything before the first definition (the license text, the include lines, "using namespace std;")
    first = next(i for i, c in enumerate(chunks) if c[2] == 'block')
    while first > 0 and chunks[first - 1][2] == 'decl' and not re.match(r'\s*using\b', strip_comments(s[chunks[first - 1][0]:chunks[first - 1][1]])): first -= 1
    preamble = s[:chunks[first][0]]

    items = []      # (index, start, end, kind, key, private_name, target)
    for i in range(first, len(chunks)):
        b, e, kind = chunks[i]
        key, is_private, private_name = describe(kind, s[b:e])
        target = targets.get(key) if key else None
        items.append([i, b, e, kind, key, private_name if is_private else None, target or 'EverQuest.cpp'])
    # A chunk the scanner could not name (comments at the end, a stray text) stays where it is; a preprocessor line after the preamble too
    used = set(it[4] for it in items if it[4])
    unknown = sorted(k for k in targets if k not in used)

    # File-private names must stay with every user
    problems = []
    for it in items:
        name = it[5]
        if not name: continue
        pat = re.compile(r'\b' + re.escape(name) + r'\b')
        for other in items:
            if other is it or other[6] == it[6]: continue
            if pat.search(strip_comments(s[other[1]:other[2]])):
                problems.append('%s (file-private, to %s) is used by %s (to %s)' % (name, it[6], other[4] or 'a chunk at byte %d' % other[1], other[6]))
    moved = {}
    for it in items:
        if it[6] != 'EverQuest.cpp': moved.setdefault(it[6], []).append(it)
    total_moved = sum(len(v) for v in moved.values())
    print('EverQuest.cpp: %d bytes, %d definitions after the preamble; %d move to %d files, %d stay' % (len(s), len(items), total_moved, len(moved),
          len(items) - total_moved))
    for name in order:
        if name in moved:
            print('  %-34s %4d definitions, %6d lines%s' % (name, len(moved[name]), sum(s.count(NL, it[1], it[2]) for it in moved[name]),
                  ' (appended: the file exists)' if os.path.exists(os.path.join(src_dir, name)) else ''))
    if unknown:
        print('names in the map that EverQuest.cpp does not define (already moved, or not in this branch): %d' % len(unknown))
        for k in unknown[:400]: print('  ' + k)
    if problems:
        print('REFUSED, nothing written: %d file-private names would be split from a user:' % len(problems))
        for p in problems: print('  ' + p)
        return 1
    if check:
        print('check only: nothing written')
        return 0

    # Byte accounting: every byte of the old file goes to exactly one place, in its old order within that place
    stay = preamble + ''.join(s[it[1]:it[2]] for it in items if it[6] == 'EverQuest.cpp')
    accounted = len(stay)
    for name, its in moved.items():
        body = ''.join(s[it[1]:it[2]] for it in its)
        accounted += len(body)
        path = os.path.join(src_dir, name)
        if os.path.exists(path):
            old = io.open(path, encoding='utf-8', newline='').read()
            if not old.endswith(eol): old += eol
            text = old + (eol if not body.startswith(eol) else '') + body
        else:
            subject = subjects.get(name, '')
            note = ('// ' + subject + eol + '// (Moved out of EverQuest.cpp by tools/split_everquest_cpp.py: the definitions are unchanged and in their old order.)' + eol + eol) if subject else ''
            # the license text is the preamble's first paragraph; then the subject; then the include lines and "using namespace std;" as they are
            # (a comment between the license and the first include is EverQuest.cpp's own and is not copied)
            lic = preamble.find(eol + eol) + len(eol + eol)
            inc = preamble.find('#include')
            text = preamble[:lic] + note + preamble[inc:] + (eol if not body.startswith(eol) else '') + body
        io.open(path, 'w', encoding='utf-8', newline='').write(text)
    assert accounted == len(s), (accounted, len(s))
    io.open(main_path, 'w', encoding='utf-8', newline='').write(stay)
    print('written; %d bytes accounted for, as before' % accounted)
    return 0

if __name__ == '__main__':
    sys.exit(main())
