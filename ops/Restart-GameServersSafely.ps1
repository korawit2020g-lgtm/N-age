# Logs every player out and checks that each character was saved before the game servers stop.
# Without this, a stop loses whatever a player gained since the last periodic save (up to ~10 min).
# Run on the game server, on its desktop, as Administrator.
#   -Mode Preview   read-only: shows who is online and what would happen (default)
#   -Mode Test      disconnects ONE character (-CharId) and checks that it was saved; nothing is stopped
#   -Mode Stop      logs everyone out, checks the saves, then runs the official stop
#   -Mode Restart   same as Stop, then runs the official start
#   -Mode Cancel    calls off a countdown that is still running
# Stop/Restart first show a countdown banner in the game for -NoticeMinutes (default 5; 0 = no warning).
# If a character is not confirmed as saved, the servers are NOT stopped unless -Force is given.
[CmdletBinding()]
param(
    [ValidateSet('Preview','Test','Stop','Restart','Cancel')][string]$Mode = 'Preview',
    [int]$CharId = 0,
    [ValidateRange(0,60)][int]$NoticeMinutes = 5,
    [ValidateRange(10,300)][int]$SaveTimeoutSeconds = 60,
    [switch]$Force,
    [string]$ServerPackage = 'C:\N-age\Server',
    [string]$SqlServer = '.\NAGE'
)
$ErrorActionPreference = 'Stop'
$agentPath = Join-Path $ServerPackage 'GameServer\agent_server\agent_server.exe'
$loginPath = Join-Path $ServerPackage 'GameServer\login_server\login_server.exe'
$manage = Join-Path $ServerPackage 'Manage-Server.ps1'
$clientPort = 100
$noticeFile = Join-Path $ServerPackage 'restart-notice.txt'   # the website passes this time on to the game clients

if (-not ('NageTcpDrop' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Net;
using System.Runtime.InteropServices;
public static class NageTcpDrop {
    [StructLayout(LayoutKind.Sequential)] struct Row { public uint State, LocalAddr, LocalPort, RemoteAddr, RemotePort; }
    [DllImport("iphlpapi.dll")] static extern int SetTcpEntry(ref Row row);
    static uint Addr(string s) { return BitConverter.ToUInt32(IPAddress.Parse(s).GetAddressBytes(), 0); }
    static uint Port(int p) { return (uint)(((p & 0xFF) << 8) | ((p >> 8) & 0xFF)); }
    // 12 = MIB_TCP_STATE_DELETE_TCB: closes this one connection; the server sees a normal lost connection.
    public static int Drop(string la, int lp, string ra, int rp) {
        var r = new Row { State = 12, LocalAddr = Addr(la), LocalPort = Port(lp), RemoteAddr = Addr(ra), RemotePort = Port(rp) };
        return SetTcpEntry(ref r);
    }
}
'@
}

function Get-NoticeSecondsLeft {
    if (-not (Test-Path -LiteralPath $noticeFile)) { return 0 }
    $at = 0L; [void][long]::TryParse([IO.File]::ReadAllText($noticeFile).Trim(), [ref]$at)
    [Math]::Max(0L, $at - [DateTimeOffset]::UtcNow.ToUnixTimeSeconds())
}
function Wait-Notice([int]$Seconds) {
    # Announces the restart, then waits. Deleting the file (-Mode Cancel) calls it off.
    $at = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + $Seconds
    [IO.File]::WriteAllText($noticeFile, "$at")
    $done = $false; $shown = -1
    try {
        while (($left = $at - [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()) -gt 0) {
            if (-not (Test-Path -LiteralPath $noticeFile)) { throw 'The countdown was cancelled. Nothing was stopped.' }
            $minute = [int][Math]::Ceiling($left / 60)
            if ($minute -ne $shown) { "  $minute minute(s) left"; $shown = $minute }
            Start-Sleep -Seconds 1
        }
        if (-not (Test-Path -LiteralPath $noticeFile)) { throw 'The countdown was cancelled. Nothing was stopped.' }
        $done = $true
    } finally { if (-not $done) { Remove-Item -LiteralPath $noticeFile -Force -ErrorAction SilentlyContinue } }
}
function Get-ServerProcess([string]$Path) {
    @(Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($Path)) -ErrorAction SilentlyContinue | Where-Object { $_.Path -ieq $Path })
}
function Get-ClientConnection([int]$ProcessId) {
    @(Get-NetTCPConnection -OwningProcess $ProcessId -LocalPort $clientPort -State Established -ErrorAction SilentlyContinue |
        Where-Object { $_.RemoteAddress -notmatch ':' })
}
function Close-ClientConnection($Connection) {
    foreach ($c in @($Connection | Where-Object { $_ })) {   # an empty list arrives as $null
        $code = [NageTcpDrop]::Drop($c.LocalAddress, $c.LocalPort, $c.RemoteAddress, $c.RemotePort)
        if ($code -in 5, 317) { throw "Windows refused to close a connection (code $code). Run as Administrator." }
    }
}
function Assert-DropWorks {
    # Tries the disconnect on a private local connection first, before anything real is touched.
    $listener = New-Object Net.Sockets.TcpListener ([Net.IPAddress]::Loopback, 0); $listener.Start()
    $client = $null; $served = $null
    try {
        $port = $listener.LocalEndpoint.Port
        $client = New-Object Net.Sockets.TcpClient ('127.0.0.1', $port); $served = $listener.AcceptTcpClient()
        Close-ClientConnection ([pscustomobject]@{ LocalAddress = '127.0.0.1'; LocalPort = $port; RemoteAddress = '127.0.0.1'; RemotePort = $client.Client.LocalEndPoint.Port })
        $served.ReceiveTimeout = 2000; $closed = $false
        try { $closed = $served.GetStream().Read((New-Object byte[] 1), 0, 1) -eq 0 }
        catch {
            $e = $_.Exception; while ($e -and $e -isnot [Net.Sockets.SocketException]) { $e = $e.InnerException }
            $closed = $e -and $e.SocketErrorCode -ne 'TimedOut'
        }
        if (-not $closed) { throw 'The disconnect self-test failed. Nothing was changed.' }
    } finally { foreach ($s in $client, $served) { if ($s) { $s.Close() } }; $listener.Stop() }
    'Disconnect self-test passed.'
}
function Read-Rows([string]$Sql) {
    $con = New-Object System.Data.SqlClient.SqlConnection "Data Source=$SqlServer;Initial Catalog=NAGE;Integrated Security=SSPI;Connect Timeout=15"
    try {
        $con.Open(); $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 20
        $t = New-Object System.Data.DataTable; $t.Load($q.ExecuteReader()); , @($t.Rows)
    } finally { $con.Close() }
}
function Get-OnlineCharacter([datetime]$Since) {
    # In game = account is logged in, and the character entered after the servers started and has not left.
    Read-Rows ("SELECT DISTINCT c.charPropID AS id, RTRIM(c.charName) AS name, c.glogin AS entered, RTRIM(CONVERT(varchar(64),l.ip)) AS ip, BINARY_CHECKSUM(c.Exp,c.HP,c.SP,c.money,c.x,c.z,c.iitem_,c.eitem_,c.titem_) AS state " +
        "FROM NAGE.dbo.CharInfo c JOIN NageMember.dbo.charname_1 n ON n.charpropid=c.charPropID JOIN NageMember.dbo.LoginTable l ON l.propid=n.propid " +
        "WHERE c.glogin>'" + $Since.ToString('yyyyMMdd HH:mm:ss') + "' AND (c.glogout IS NULL OR c.glogin>c.glogout)")
}
function Wait-CharacterSaved($Characters, [datetime]$Since, [int]$Seconds, [int]$AgentId) {
    # The game writes glogout when it finishes a character's logout.
    $pending = @($Characters); $timer = [Diagnostics.Stopwatch]::StartNew()
    while ($pending.Count -and $timer.Elapsed.TotalSeconds -lt $Seconds) {
        if ($AgentId) { Close-ClientConnection (Get-ClientConnection $AgentId) }   # anyone who came back
        Start-Sleep -Seconds 2
        $ids = ($pending | ForEach-Object { [int]$_.id }) -join ','
        $done = @(Read-Rows "SELECT charPropID AS id FROM dbo.CharInfo WHERE charPropID IN ($ids) AND glogout>='$($Since.ToString('yyyyMMdd HH:mm:ss'))'" | ForEach-Object { $_ } | ForEach-Object { [int]$_.id })
        $pending = @($pending | Where-Object { [int]$_.id -notin $done })
    }
    , $pending
}

if ($Mode -eq 'Cancel') {
    if (Get-NoticeSecondsLeft) { Remove-Item -LiteralPath $noticeFile -Force; 'Countdown cancelled.' }
    else { 'No countdown is running. If one just ended, the shutdown has already begun.' }
    return
}

$agent = Get-ServerProcess $agentPath
if ($agent.Count -ne 1) { throw "Expected one running agent_server.exe, found $($agent.Count). Nothing was changed." }
$agent = $agent[0]
$online = @(Get-OnlineCharacter $agent.StartTime | ForEach-Object { $_ })
$links = Get-ClientConnection $agent.Id
"Player connections: $($links.Count). Characters in game: $($online.Count)."
foreach ($o in $online) { "  $($o.id)  $($o.name)  entered $(([datetime]$o.entered).ToString('HH:mm:ss'))" }

if ($Mode -eq 'Preview') { 'PREVIEW ONLY: nothing was changed.'; return }
$me = New-Object Security.Principal.WindowsPrincipal ([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw 'Run as Administrator. Nothing was changed.' }

Assert-DropWorks

if ($Mode -eq 'Test') {
    $one = @($online | Where-Object { [int]$_.id -eq $CharId })
    if ($one.Count -ne 1) { throw "Character $CharId is not in game. Nothing was changed." }
    $link = @($links | Where-Object { $_.RemoteAddress -eq $one[0].ip })
    if ($link.Count -ne 1) { throw "Found $($link.Count) connections from this player's address; exactly 1 is needed so nobody else is disconnected. Nothing was changed." }
    $since = (Get-Date).AddSeconds(-1)
    Close-ClientConnection $link
    $left = Wait-CharacterSaved $one $since $SaveTimeoutSeconds 0
    if (@($left).Count) { "TEST FAILED: $($one[0].name) was not confirmed as saved within $SaveTimeoutSeconds seconds." }
    else {
        $now = @(Read-Rows "SELECT BINARY_CHECKSUM(Exp,HP,SP,money,x,z,iitem_,eitem_,titem_) AS state FROM dbo.CharInfo WHERE charPropID=$CharId" | ForEach-Object { $_ })[0].state
        "TEST PASSED: $($one[0].name) was logged out."
        if ($now -ne $one[0].state) { '  New progress, position or items were written to the database.' }
        else { '  Stored data is the same as at the previous save, so this run does not show whether new changes are written.' }
    }
    return
}

# Stop / Restart. The official stop closes windows, so it must run in the servers' own desktop session.
if ((Get-Process -Id $PID).SessionId -ne $agent.SessionId) { throw "Run this on the desktop session that hosts the game servers (session $($agent.SessionId)). Nothing was changed." }
. (Join-Path $ServerPackage 'Control\Stop-Functions.ps1')
if ($NoticeMinutes -and $online.Count) {
    if (Get-NoticeSecondsLeft) { throw 'Another countdown is already running. Nothing was changed.' }
    "Announcing the restart in game, $NoticeMinutes minute(s) ahead..."
    Wait-Notice ($NoticeMinutes * 60)
}
$since = (Get-Date).AddSeconds(-1)
'Closing the login server so nobody can enter...'
foreach ($t in @(Get-NageShutdownInventory (Join-Path $ServerPackage 'GameServer') | Where-Object { $_.ExecutablePath -ieq $loginPath })) { "  $(Stop-NageVerifiedFallback $t)" }
# Someone may have entered since the first look.
$online = @(Get-OnlineCharacter $agent.StartTime | ForEach-Object { $_ })
"Logging out $($online.Count) character(s)..."
Close-ClientConnection (Get-ClientConnection $agent.Id)
$left = @(Wait-CharacterSaved $online $since $SaveTimeoutSeconds $agent.Id | ForEach-Object { $_ })
if ($left.Count) {
    "NOT CONFIRMED AS SAVED: $(($left | ForEach-Object { "$($_.id) $($_.name)" }) -join ', ')"
    if (-not $Force) {
        throw "The game servers were NOT stopped, but the login server is closed. Run again with -Force to stop anyway, or run Manage-Server.ps1 -Mode Start to reopen the login server."
    }
} else { "All $($online.Count) character(s) are saved." }
Start-Sleep -Seconds 3

& $manage -Mode Stop -NoNotepad
$running = @(Get-Process | Where-Object { $_.Path -like (Join-Path $ServerPackage 'GameServer\*') })
if ($running.Count) { throw "$($running.Count) game process(es) are still running. The servers were not started again." }
if ($Mode -eq 'Restart') { & $manage -Mode Start -NoNotepad }
