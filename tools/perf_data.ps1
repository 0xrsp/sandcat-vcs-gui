<#
.SYNOPSIS
    Builds the performance test repositories of docs/DESIGN.md §12 (reproducible: fixed contents, dates, identities).

.DESCRIPTION
    Creates, under -Root (never inside a repository of yours):
      gitgit     a clone of https://github.com/git/git (read-only network access; used as-is, nothing is written to it
                 except what `git clone` writes)
      bigtree    ~100k tracked files in a 5-level tree, a 10 MB text file, a commit touching 20k files, then ~1000
                 modified + ~1000 untracked files and an ignored build folder (out/, 5000 files) in the working tree
      branches   20k linear commits + 1000 local branches, each tracking refs/remotes/origin/<name> which is 50
                 commits behind and 1 commit diverged; refs packed (as after a clone / gc)
      history    200k commits (a merge of a side line every 25 commits), no commit-graph
    Each part is skipped when its directory exists (delete it to rebuild). -Only picks parts.

.EXAMPLE
    powershell -File tools/perf_data.ps1 -Root $env:TEMP\lwgh-perf
    powershell -File tools/perf_data.ps1 -Root $env:TEMP\lwgh-perf -Only branches,history
#>
param(
    [Parameter(Mandatory = $true)][string]$Root,
    [string[]]$Only = @('gitgit', 'bigtree', 'branches', 'history')
)
$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding($false)
New-Item -ItemType Directory -Force -Path $Root | Out-Null
$Root = (Resolve-Path $Root).Path

# Isolated git config: the user's global config (hooks, fsmonitor, signing) never applies while generating.
$env:GIT_CONFIG_NOSYSTEM = '1'
$env:GIT_CONFIG_GLOBAL = Join-Path $Root 'gitconfig'
[IO.File]::WriteAllText($env:GIT_CONFIG_GLOBAL, "[user]`n`tname = Perf`n`temail = perf@example.com`n[core]`n`tautocrlf = false`n[init]`n`tdefaultBranch = main`n", $utf8)

$Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })    # "-Only a,b" through -File is one string

function Git([string]$dir, [string[]]$a) {
    & git.exe -C $dir @a
    if ($LASTEXITCODE -ne 0) { throw "git $($a -join ' ') failed in $dir" }
}

function FastImport([string]$dir, [System.Text.StringBuilder]$sb) {
    $file = Join-Path $Root 'fast-import.txt'
    [IO.File]::WriteAllText($file, $sb.ToString(), $utf8)
    $p = Start-Process -FilePath git -ArgumentList 'fast-import', '--quiet' -WorkingDirectory $dir -RedirectStandardInput $file -NoNewWindow -Wait -PassThru
    Remove-Item $file
    if ($p.ExitCode -ne 0) { throw "fast-import failed in $dir" }
}

# One commit for fast-import. $files: @( @(path, content), ... ); $merge: mark or 0.
function Commit([System.Text.StringBuilder]$sb, [string]$ref, [int]$mark, [long]$time, [string]$msg, [int]$from, [int]$merge, $files) {
    [void]$sb.Append("commit $ref`nmark :$mark`n")
    $who = "Dev $($mark % 7) <dev$($mark % 7)@example.com> $time +0000"
    [void]$sb.Append("author $who`ncommitter $who`n")
    [void]$sb.Append("data $($utf8.GetByteCount($msg))`n$msg`n")
    if ($from) { [void]$sb.Append("from :$from`n") }
    if ($merge) { [void]$sb.Append("merge :$merge`n") }
    foreach ($f in $files) {
        [void]$sb.Append("M 644 inline $($f[0])`ndata $($utf8.GetByteCount($f[1]))`n$($f[1])`n")
    }
}

function NewRepo([string]$name) {
    $dir = Join-Path $Root $name
    if (Test-Path $dir) { Write-Host "$name exists, skipped"; return $null }
    Git $Root @('init', '-q', '-b', 'main', $name)
    return $dir
}

$t0 = Get-Date

if ($Only -contains 'gitgit') {
    $dir = Join-Path $Root 'gitgit'
    if (Test-Path $dir) { Write-Host 'gitgit exists, skipped' }
    else {
        Write-Host 'cloning git/git ...'
        Git $Root @('clone', '-q', 'https://github.com/git/git', 'gitgit')
    }
}

if ($Only -contains 'bigtree') {
    $dir = NewRepo 'bigtree'
    if ($dir) {
        Write-Host 'bigtree: 100k files ...'
        # Tree: d0..d9 / e0..e9 / f0..f9 / g0..g9 / file0..file9.txt = 100000 files.
        $sb = New-Object System.Text.StringBuilder (16MB)
        $files = New-Object System.Collections.ArrayList
        for ($a = 0; $a -lt 10; $a++) { for ($b = 0; $b -lt 10; $b++) { for ($c = 0; $c -lt 10; $c++) { for ($d = 0; $d -lt 10; $d++) {
            for ($e = 0; $e -lt 10; $e++) {
                $p = "src/d$a/e$b/f$c/g$d/file$e.txt"
                [void]$files.Add(@($p, "line 1 of $p`nline 2`nline 3`n"))
            }
        } } } }
        $big = New-Object System.Text.StringBuilder (12MB)
        for ($i = 0; $i -lt 200000; $i++) { [void]$big.Append("big line $i some text to make it about fifty bytes long`n") }
        [void]$files.Add(@('big.txt', $big.ToString()))
        [void]$files.Add(@('.gitignore', "out/`n*.obj`n"))
        Commit $sb 'refs/heads/main' 1 1700000000 'Initial tree' 0 0 $files
        # A commit touching 20k files (commit detail / diff of every file).
        $touch = New-Object System.Collections.ArrayList
        for ($i = 0; $i -lt 20000; $i++) { $p = $files[$i * 5][0]; [void]$touch.Add(@($p, "line 1 of $p`nline 2 changed`nline 3`n")) }
        Commit $sb 'refs/heads/main' 2 1700000600 'Touch 20000 files' 1 0 $touch
        FastImport $dir $sb
        Write-Host 'bigtree: checkout ...'
        Git $dir @('reset', '-q', '--hard', 'main')
        Write-Host 'bigtree: working tree changes ...'
        # ~1000 modified tracked files (every 100th), ~1000 untracked files in 100 new folders + 100 next to tracked
        # ones, the big file changed on every 10th line, 5000 ignored build outputs.
        for ($i = 0; $i -lt 100000; $i += 100) {
            $p = Join-Path $dir ($files[$i][0] -replace '/', '\')
            [IO.File]::AppendAllText($p, "modified`n", $utf8)
        }
        for ($i = 0; $i -lt 100; $i++) {
            $nd = Join-Path $dir "new/n$i"
            New-Item -ItemType Directory -Force -Path $nd | Out-Null
            for ($j = 0; $j -lt 9; $j++) { [IO.File]::WriteAllText((Join-Path $nd "u$j.txt"), "untracked $i $j`n", $utf8) }
            $p = Join-Path $dir (($files[$i * 997][0] -replace '/', '\') + '.new')
            [IO.File]::WriteAllText($p, "untracked next to tracked $i`n", $utf8)
        }
        $big = New-Object System.Text.StringBuilder (12MB)
        for ($i = 0; $i -lt 200000; $i++) {
            if ($i % 10 -eq 0) { [void]$big.Append("big line $i CHANGED`n") }
            else { [void]$big.Append("big line $i some text to make it about fifty bytes long`n") }
        }
        [IO.File]::WriteAllText((Join-Path $dir 'big.txt'), $big.ToString(), $utf8)
        for ($i = 0; $i -lt 50; $i++) {
            $od = Join-Path $dir "out/o$i"
            New-Item -ItemType Directory -Force -Path $od | Out-Null
            for ($j = 0; $j -lt 100; $j++) { [IO.File]::WriteAllText((Join-Path $od "x$j.obj"), "obj $i $j`n", $utf8) }
        }
    }
}

if ($Only -contains 'branches') {
    $dir = NewRepo 'branches'
    if ($dir) {
        Write-Host 'branches: 20k commits + 1000 branches ...'
        $sb = New-Object System.Text.StringBuilder (16MB)
        $n = 20000
        for ($i = 1; $i -le $n; $i++) {
            Commit $sb 'refs/heads/main' $i (1700000000 + $i * 60) "Commit $i" ($(if ($i -gt 1) { $i - 1 } else { 0 })) 0 @(, @('main.txt', "v$i`n"))
        }
        $mark = $n
        $cfg = New-Object System.Text.StringBuilder
        [void]$cfg.Append("[remote `"origin`"]`n`turl = https://example.invalid/branches.git`n`tfetch = +refs/heads/*:refs/remotes/origin/*`n")
        for ($b = 0; $b -lt 1000; $b++) {
            # Tips spread over the history: local = base + 1 own commit, origin/<name> = base - 50 + 1 own commit.
            $base = 100 + $b * 19
            $mark++
            Commit $sb "refs/heads/topic/b$b" $mark (1700000000 + $base * 60 + 30) "Local work on b$b" $base 0 @(, @("b$b.txt", "local $b`n"))
            $mark++
            Commit $sb "refs/remotes/origin/topic/b$b" $mark (1700000000 + $base * 60 + 20) "Remote work on b$b" ($base - 50) 0 @(, @("b$b.txt", "remote $b`n"))
            [void]$cfg.Append("[branch `"topic/b$b`"]`n`tremote = origin`n`tmerge = refs/heads/topic/b$b`n")
        }
        [void]$sb.Append("reset refs/remotes/origin/main`nfrom :$n`n")
        FastImport $dir $sb
        [IO.File]::AppendAllText((Join-Path $dir '.git\config'), $cfg.ToString(), $utf8)
        Git $dir @('symbolic-ref', 'refs/remotes/origin/HEAD', 'refs/remotes/origin/main')
        Git $dir @('config', 'branch.main.remote', 'origin')
        Git $dir @('config', 'branch.main.merge', 'refs/heads/main')
        Git $dir @('reset', '-q', '--hard', 'main')
        Git $dir @('pack-refs', '--all')
    }
}

if ($Only -contains 'history') {
    $dir = NewRepo 'history'
    if ($dir) {
        Write-Host 'history: 200k commits ...'
        $sb = New-Object System.Text.StringBuilder (64MB)
        $n = 200000
        $side = 1000000
        for ($i = 1; $i -le $n; $i++) {
            if ($i % 25 -eq 0) {
                $side++
                Commit $sb 'refs/heads/side' $side (1700000000 + ($i - 12) * 60 + 7) "Side work $i" ($i - 10) 0 @(, @('side.txt', "s$i`n"))
                Commit $sb 'refs/heads/main' $i (1700000000 + $i * 60) "Merge side $i" ($i - 1) $side @(, @('main.txt', "v$i`n"))
            } else {
                Commit $sb 'refs/heads/main' $i (1700000000 + $i * 60) "Commit $i" ($(if ($i -gt 1) { $i - 1 } else { 0 })) 0 @(, @('main.txt', "v$i`n"))
            }
        }
        FastImport $dir $sb
        Git $dir @('reset', '-q', '--hard', 'main')
    }
}

Write-Host ("done in {0:n0} s" -f ((Get-Date) - $t0).TotalSeconds)
