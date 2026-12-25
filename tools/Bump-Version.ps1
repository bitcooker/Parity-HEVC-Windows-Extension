#Requires -Version 7
<#
.SYNOPSIS
    Sets the version for a release: updates version.txt, commits it and creates the matching tag.

.DESCRIPTION
    The version (MAJOR.MINOR.PATCH, Semantic Versioning) lives only in version.txt. Every binary, the setup
    and the MSI are built with it, plus the build number (the number of commits) as the fourth part.
    Pushing the tag vMAJOR.MINOR.PATCH starts .github/workflows/release.yml, which checks that the tag,
    version.txt and the built binaries agree before it publishes the release.

    The version must be higher than the current one, the working tree clean, and the tag new. The commit
    and the annotated tag are signed if Git is configured to sign them.

    MAJOR: incompatible changes (for example dropping a Windows version or a supported app).
    MINOR: new features. PATCH: fixes.

.EXAMPLE
    tools/Bump-Version.ps1 0.2.0          # commit and tag locally; push with: git push --atomic origin HEAD v0.2.0
    tools/Bump-Version.ps1 0.2.0 -Push    # also push the commit and the tag, which starts the release
#>
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 bitcooker
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $Version,

    # Push the commit and the tag in one atomic push, which starts the release workflow.
    [switch] $Push
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
$versionFile = Join-Path $repoRoot 'version.txt'

if ($Version -notmatch '^\d+\.\d+\.\d+$') {
    throw "The version must be MAJOR.MINOR.PATCH, such as 0.2.0, not '$Version'."
}
$current = (Get-Content $versionFile -Raw).Trim()
if ([version]$Version -le [version]$current) {
    throw "The version must be higher than the current $current."
}
$tag = "v$Version"

function Invoke-Git {
    & git -C $repoRoot @args
    if ($LASTEXITCODE -ne 0) { throw "git $($args -join ' ') failed with exit code $LASTEXITCODE." }
}

if (Invoke-Git status --porcelain) {
    throw 'The working tree has uncommitted changes; commit or stash them first.'
}
if (& git -C $repoRoot rev-parse -q --verify "refs/tags/$tag") {
    throw "The tag $tag exists already."
}
if (& git -C $repoRoot ls-remote --tags origin "refs/tags/$tag") {
    throw "The tag $tag exists on origin already."
}

Set-Content $versionFile $Version
Invoke-Git add version.txt
Invoke-Git commit -q -m "chore: release $Version"
Invoke-Git tag -a $tag -m "Parity HEVC Extension $Version"
$build = (Invoke-Git rev-list --count HEAD).Trim()
Write-Host "Version $current -> $Version (this commit builds as $Version.$build), tagged $tag."

if ($Push) {
    Invoke-Git push --atomic origin HEAD $tag
    Write-Host "Pushed; the release workflow builds and publishes $tag."
}
else {
    Write-Host "Push to release: git push --atomic origin HEAD $tag"
}
