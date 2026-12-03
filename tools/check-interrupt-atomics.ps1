<#
.SYNOPSIS
  Fails unless every place the game disables interrupts wraps one lone atomic, which is what makes skip_msr safe.

.DESCRIPTION
  The manifest sets skip_msr: ReXGlue then emits nothing for mfmsr and mtmsrd instead of taking one process-wide
  mutex. That is only right while each "mtmsrd r13" (interrupts off) is followed, on every path to the next mtmsrd
  (interrupts on again), by a single load-reserve (lwarx/ldarx), at most an add or a compare and branches, and a
  store-conditional (stwcx./stdcx.) last: the store-conditional is a host compare-and-swap, so such a site needs no
  lock. This walks every path through the generated code's instruction comments, following branches to their labels,
  and stops the build if a site holds anything else (a codegen or game change could add one).

.EXAMPLE
  .\tools\check-interrupt-atomics.ps1            # checks generated\default
#>
param([string]$Generated)
$ErrorActionPreference = 'Stop'
$Root = Split-Path $PSScriptRoot -Parent
if (-not $Generated) { $Generated = Join-Path $Root 'generated\default' }

$allowed = @{ lwarx = 'load'; ldarx = 'load'; 'stwcx.' = 'store'; 'stdcx.' = 'store'; add = 'op'; addi = 'op'
              cmpw = 'op'; cmpd = 'op'; cmplw = 'op'; cmpld = 'op'; cmpwi = 'op'; cmpdi = 'op'; bne = 'branch'
              beq = 'branch'; b = 'jump' }
$sites = 0
$problems = [Collections.Generic.List[string]]::new()

foreach ($file in Get-ChildItem $Generated -Filter '*_recomp.*.cpp') {
    # The instruction comments and labels, in order, and where each label is.
    $items = [Collections.Generic.List[string]]::new()
    $labels = @{}
    foreach ($line in [IO.File]::ReadLines($file.FullName)) {
        if ($line -match '^loc_([0-9A-F]{8}):') { $labels[$Matches[1]] = $items.Count }
        elseif ($line -match '^\s*// ([a-z].*)$') { $items.Add($Matches[1].Trim()) }
    }
    for ($i = 0; $i -lt $items.Count; $i++) {
        if ($items[$i] -notmatch '^mtmsrd r13,') { continue }
        $sites++
        # Each path: where it is, and how many load-reserves it has passed.
        $paths = [Collections.Generic.Stack[object]]::new()
        $paths.Push(@(($i + 1), 0, $false, 0))
        $where = "$($file.Name) at the interrupt-disable after '$($items[$i - 1])' (instruction $i)"
        while ($paths.Count) {
            $at, $loads, $lastStore, $steps = $paths.Pop()
            while ($true) {
                if (++$steps -gt 32 -or $at -ge $items.Count) { $problems.Add("$where : a path runs on too long"); break }
                $insn = $items[$at]
                $op = ($insn -split '\s+')[0]
                if ($op -eq 'mtmsrd') {
                    if ($insn -match '^mtmsrd r13,') { $problems.Add("$where : interrupts disabled twice") }
                    elseif ($loads -ne 1 -or -not $lastStore) { $problems.Add("$where : a path re-enables interrupts without exactly one load-reserve and a final store-conditional") }
                    break
                }
                $kind = $allowed[$op]
                if (-not $kind) { $problems.Add("$where : '$insn' inside the disabled section"); break }
                if ($kind -eq 'load') { $loads++ }
                $lastStore = $kind -eq 'store'
                if ($kind -eq 'branch' -or $kind -eq 'jump') {
                    if ($insn -notmatch '0x([0-9a-f]{8})$' -or -not $labels.ContainsKey($Matches[1].ToUpper())) {
                        $problems.Add("$where : '$insn' leaves the function"); break
                    }
                    $target = $labels[$Matches[1].ToUpper()]
                    if ($kind -eq 'jump') { $at = $target; continue }
                    $paths.Push(@($target, $loads, $false, $steps))
                }
                $at++
            }
        }
    }
}

if ($problems.Count) {
    $problems | ForEach-Object { Write-Host "  $_" }
    throw "skip_msr is unsafe for this code: $($problems.Count) problem(s) at the game's $sites interrupt-disabled sites (see the manifest)"
}
Write-Host "Interrupt-disabled sites: $sites, each a lone atomic (skip_msr is safe)."
