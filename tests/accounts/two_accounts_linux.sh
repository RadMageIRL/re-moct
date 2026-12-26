#!/bin/bash
# two_accounts_linux.sh PROGRAM : two real accounts on one machine, each with an engine of its own.
# FOR A MACHINE THAT IS THROWN AWAY (CI): it needs root, and it adds two users. PROGRAM is a build
# with the silent device. Experimental (detachable engine).
[ "$(id -u)" = 0 ] && [ -n "$CI" ] || { echo "only as root on a CI machine: it adds users"; exit 2; }
X=$(readlink -f "$1"); P=0; F=0
for u in rmxa rmxb; do useradd -m -s /bin/bash $u; done; install -d -m 755 /opt/rmx; cp -r "$(dirname "$X")/." /opt/rmx/; X=/opt/rmx/remoct-x; chmod -R a+rX /opt/rmx
as() { local u=$1; shift; su "$u" -c "cd /; unset XDG_RUNTIME_DIR; export http_proxy=http://127.0.0.1:9 https_proxy=http://127.0.0.1:9; $*" 2>&1; }
say() { if [ "$2" = "$3" ]; then P=$((P+1)); echo "PASS $1: $2"; else F=$((F+1)); echo "FAIL $1: got '$2' wanted '$3'"; fi; }
vol() { as "$1" "$X status --json" | python3 -c 'import sys,json; print(int(json.load(sys.stdin)["volume"]))'; }
A=$(id -u rmxa); B=$(id -u rmxb); DA=/tmp/remoct-x-$A

say "nobody runs yet: rmxa"            "$(as rmxa "$X status >/dev/null; echo \$?" | tail -1)" 3
say "rmxa starts an engine"            "$(as rmxa "$X --daemon >/dev/null; echo \$?" | tail -1)" 0
say "rmxa reaches it"                  "$(as rmxa "$X volume 33 >/dev/null; echo \$?" | tail -1) $(vol rmxa)" "0 33"
say "its folder and socket"            "$(stat -c '%a %U' $DA $DA/engine.sock | tr '\n' ' ')" "700 rmxa 600 rmxa "
say "rmxb sees no engine"              "$(as rmxb "$X status >/dev/null; echo \$?" | tail -1)" 3
say "rmxb can not look into the folder" "$(as rmxb "ls $DA >/dev/null 2>&1; echo \$?")" 2
RAW="import socket,sys
s=socket.socket(socket.AF_UNIX); s.settimeout(3)
try:
    s.connect('$DA/engine.sock'); s.sendall(b'\\x02\\x00\\x00\\x00{}'); print('answer' if s.recv(100) else 'closed')
except PermissionError: print('denied')
except OSError as e: print('closed')"
echo "$RAW" > /opt/rmx/raw.py; chmod 644 /opt/rmx/raw.py
say "rmxb connects to the socket by hand" "$(as rmxb python3 /opt/rmx/raw.py)" "denied"
chmod 755 $DA; chmod 666 $DA/engine.sock      # the doors opened on purpose: what is left is the kernel's word about who calls
say "the same with folder and socket open"  "$(as rmxb python3 /opt/rmx/raw.py)" "closed"
say "and rmxa's own call still works"    "$(as rmxa python3 /opt/rmx/raw.py)" "answer"
chmod 700 $DA; chmod 600 $DA/engine.sock

say "rmxb starts an engine beside it"  "$(as rmxb "$X --daemon >/dev/null; echo \$?" | tail -1)" 0
say "each has its own volume"          "$(as rmxb "$X volume 44 >/dev/null"; vol rmxa) $(vol rmxb)" "33 44"
say "rmxb ends its own only"           "$(as rmxb "$X shutdown >/dev/null; echo \$?" | tail -1) $(sleep 1; vol rmxa)" "0 33"
say "rmxa ends"                        "$(as rmxa "$X shutdown >/dev/null; echo \$?" | tail -1)" 0

# rmxb was here first: the place where rmxa's engine would live, made by somebody else
mv $DA /tmp/was-rmxa; as rmxb "mkdir -m 777 $DA"; r=$(as rmxa "$X --daemon >/tmp/a.out 2>&1; echo \$?" | tail -1)
say "a folder made by rmxb is not used" "$([ "$r" != 0 ] && echo refused) $(ls -A $DA | wc -l)" "refused 0"; cat /tmp/a.out
mv $DA /tmp/was-rmxb; as rmxb "mkdir -m 700 /tmp/trap; ln -s /tmp/trap $DA"; r=$(as rmxa "$X --daemon >/dev/null 2>&1; echo \$?" | tail -1)
say "and a link made by rmxb is not followed" "$([ "$r" != 0 ] && echo refused)" "refused"
echo "RESULT: $P passed, $F failed"; [ $F = 0 ]
