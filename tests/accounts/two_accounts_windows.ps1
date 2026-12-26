# two_accounts_windows.ps1 PROGRAM-FOLDER : two real accounts on one machine, each with an engine of its own.
# FOR A MACHINE THAT IS THROWN AWAY (CI): it needs an administrator, and it adds a user. The folder holds a
# build with the silent device, and its DLLs. Experimental (detachable engine).
param([Parameter(Mandatory)][string]$From)
if (-not $env:CI) { "only on a CI machine: it adds a user"; exit 2 }
$ErrorActionPreference = 'Stop'; $script:P = 0; $script:F = 0
function Say($what, $got, $want) { if ("$got" -eq "$want") { $script:P++; "PASS ${what}: $got" } else { $script:F++; "FAIL ${what}: got '$got' wanted '$want'" } }
$D = 'C:\rmx-two'; New-Item -ItemType Directory $D | Out-Null; Copy-Item "$From\*" $D -Recurse; New-Item -ItemType Directory "$D\out" | Out-Null
& icacls $D /grant '*S-1-5-32-545:(OI)(CI)RX' /T /Q | Out-Null; & icacls "$D\out" /grant '*S-1-5-32-545:(OI)(CI)M' /Q | Out-Null
$X = "$D\remoct-x.exe"; $env:http_proxy = $env:https_proxy = 'http://127.0.0.1:9'
$pw = 'Rm9!' + [guid]::NewGuid().ToString('N'); $sec = ConvertTo-SecureString $pw -AsPlainText -Force
New-LocalUser -Name rmxb -Password $sec | Out-Null; Add-LocalGroupMember -SID 'S-1-5-32-545' -Member rmxb -ErrorAction SilentlyContinue
$cred = New-Object System.Management.Automation.PSCredential("$env:COMPUTERNAME\rmxb", $sec); $n = 0
function StartB([string]$exe, [string[]]$a) { $script:n++; $o = "$D\out\$script:n"
  $line = "/d /c set `"APPDATA=$D\out`"&& set `"TEMP=$D\out`"&& set `"TMP=$D\out`"&& $exe " + ($a -join ' ')      # settings and log of its own
  $p = Start-Process -FilePath "$env:SystemRoot\System32\cmd.exe" -ArgumentList $line -Credential $cred -LoadUserProfile -WorkingDirectory $D -PassThru -RedirectStandardOutput "$o.txt" -RedirectStandardError "$o.err"
  $null = $p.Handle; $p }
function AsB([string]$exe, [string[]]$a) { $p = StartB $exe $a; if (-not $p.WaitForExit(30000)) { $p.Kill(); return 'no end' }
  $script:said = "$(Get-Content "$D\out\$script:n.txt" -Raw)".Trim(); $p.ExitCode }
function Pipes { @([IO.Directory]::GetFiles('\\.\pipe\') | Where-Object { $_ -like '*\remoct-x-*' } | ForEach-Object { $_ -replace '^.*\\', '' }) }
function A { $o = & $X @args 2>&1 | Out-String; $script:said = $o.Trim(); $LASTEXITCODE }
$ps = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"

AsB $ps @('-NoProfile','-Command','whoami') | Out-Null; "the second account: $($script:said -replace '^.*\\','')"
Say 'really another account' ($script:said -like '*\rmxb') $true
$ErrorActionPreference = 'Continue'
Say 'the first account: no engine yet' (A status) 3
Start-Process -FilePath $X -ArgumentList '--daemon' -WindowStyle Hidden; Start-Sleep 4
Say 'it runs one' (A volume 33) 0
$null = A status --json; Say 'and reaches it' ($script:said | ConvertFrom-Json).volume 33
$mine = @(Pipes); Say 'one pipe' $mine.Count 1
Say 'the second account sees no engine' (AsB $X @('status')) 3
@"
param([string]`$name)
try { `$c = New-Object IO.Pipes.NamedPipeClientStream('.', `$name, [IO.Pipes.PipeDirection]::InOut); `$c.Connect(3000); 'connected' }
catch [UnauthorizedAccessException] { 'denied' } catch { `$_.Exception.InnerException.GetType().Name + ' ' + `$_.Exception.GetType().Name + ' ' + `$_.Exception.Message }
"@ | Set-Content "$D\raw.ps1"
$null = AsB $ps @('-NoProfile','-ExecutionPolicy','Bypass','-File',"$D\raw.ps1",$mine[0]); $raw = $script:said
Say 'it opens the pipe by hand' ($(if ($raw -match 'denied|UnauthorizedAccess|Access to the path is denied') { 'denied' } else { $raw })) 'denied'
$own = & $ps -NoProfile -ExecutionPolicy Bypass -File "$D\raw.ps1" $mine[0]; Say 'the first account opens it by hand' $own 'connected'

$null = StartB $X @('--daemon'); Start-Sleep 5
Say 'the second account runs one beside it' (AsB $X @('volume','44')) 0
Say 'two pipes' (@(Pipes).Count) 2
$null = AsB $X @('status','--json'); $vb = ($script:said | ConvertFrom-Json).volume; $null = A status --json; $va = ($script:said | ConvertFrom-Json).volume
Say 'each has its own volume' "$va $vb" '33 44'
Say 'the second account ends its own' (AsB $X @('shutdown')) 0; Start-Sleep 2
Say 'the first one still runs' "$(A status) $(@(Pipes) -join ' ')" "0 $($mine[0])"
Say 'and ends' (A shutdown) 0; Start-Sleep 2; Say 'no pipe is left' (@(Pipes).Count) 0

# the second account is first: a pipe under the name that the first account's engine would use
@"
param([string]`$name)
`$s = New-Object IO.Pipes.NamedPipeServerStream(`$name, [IO.Pipes.PipeDirection]::InOut, 4, [IO.Pipes.PipeTransmissionMode]::Byte, [IO.Pipes.PipeOptions]::Asynchronous); `$t = `$s.WaitForConnectionAsync(); 'open'
`$b = New-Object byte[] 4096; `$end = (Get-Date).AddSeconds(40)      # it stays: a caller that hangs up does not make room for an engine
while ((Get-Date) -lt `$end) { if (`$t.IsCompleted) { `$r = `$s.ReadAsync(`$b, 0, 4096); if (`$r.Wait(3000)) { "heard `$(`$r.Result) bytes" }; `$s.Disconnect(); `$t = `$s.WaitForConnectionAsync() }; Start-Sleep -Milliseconds 100 }
"@ | Set-Content "$D\squat.ps1"
$sq = StartB $ps @('-NoProfile','-ExecutionPolicy','Bypass','-File',"$D\squat.ps1",$mine[0]); $on = $script:n; Start-Sleep 5
Say 'the pipe of the second account is there' (@(Pipes) -contains $mine[0]) $true
$r = A status; "status says ($r): $script:said"; Say 'the first account does not take it for its engine' ($r -ne 0) $true
$r = A --daemon; "--daemon says ($r): $script:said"; Say 'and starts no engine on it' ($r -ne 0) $true
Say 'the pipe of the second account is still there' (@(Pipes) -contains $mine[0]) $true; $null = $sq.WaitForExit(60000); $h = "$(Get-Content "$D\out\$on.txt" -Raw)"; Say 'and tells it nothing' ($h -match 'heard [1-9]') $false
"RESULT: $script:P passed, $script:F failed"; exit [int]($script:F -ne 0)
