#!/usr/bin/env powershell

param (
  [Parameter(Position = 0, Mandatory = $false)]
  [string]$BuildRoot = $null,
  [Parameter(Position = 1, Mandatory = $false)]
  [string]$SourceRoot = $null
)

$lastSvnRevision = 6962
$lastSvnHash = '16cd907fe7482cb54a7374cd28b8501f138116be'
$defineNumberMatch = [regex] '^#define\s+(\w+)\s+(\d+)$'
$defineStringMatch = [regex] "^#define\s+(\w+)\s+[`"']?(.+?)[`"']?$"
# Only this project's release tags (Q01): aeg-v1.2.3, aeg-v1.2.3-rc.1; upstream Aegisub's v3.x tags are not ours
$semVerMatch = [regex] '^aeg-v(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?$'

$repositoryRootPath = Join-Path $PSScriptRoot .. | Resolve-Path
if (!(git -C $repositoryRootPath rev-parse --is-inside-work-tree 2>$null)) {
  throw "$repositoryRootPath is not a git repository"
}

if ($BuildRoot -eq $null -or $BuildRoot.Trim() -eq "")  {
  $BuildRoot = $repositoryRootPath
}

# support legacy in-tree builds
if ([System.IO.Path]::GetFullPath([System.IO.Path]::Combine((pwd).Path, $BuildRoot)) -eq
  [System.IO.Path]::GetFullPath([System.IO.Path]::Combine((pwd).Path, $repositoryRootPath))) {
    $BuildRoot = Join-Path $repositoryRootPath 'build'
  }
$gitVersionHeaderPath = Join-Path $BuildRoot 'git_version.h'

$version = @{}
if (Test-Path $gitVersionHeaderPath) {
  Get-Content $gitVersionHeaderPath | %{$_.Trim()} | ?{$_} | %{
    # break, as switch goes on to the clauses after one that matches, and
    # a number matches the string's too
    switch -regex ($_) {
      $defineNumberMatch {
        $version[$Matches[1]] = [int]$Matches[2];
        break
      }
      $defineStringMatch {
        $version[$Matches[1]] = $Matches[2];
      }
    }
  }
}

$gitRevision = $lastSvnRevision + ((git -C $repositoryRootPath log --pretty=oneline "$($lastSvnHash)..HEAD" 2>$null | Measure-Object).Count)
$gitBranch = [string](git -C $repositoryRootPath symbolic-ref --short HEAD 2>$null)
if ([string]::IsNullOrEmpty($gitBranch)) {
  $gitBranch = [Environment]::GetEnvironmentVariable('AEGISUB_BUILD_BRANCH')
}
$gitBranch = (($gitBranch -replace '[^A-Za-z0-9._-]', '-') -replace '-+', '-').Trim('-')
if ([string]::IsNullOrEmpty($gitBranch)) {
  $gitBranch = 'unnamed-branch'
}
$gitHash = git -C $repositoryRootPath rev-parse --short HEAD 2>$null
$gitVersionString = $gitRevision, $gitBranch, $gitHash -join '-'
$exactGitTag = git -C $repositoryRootPath describe --exact-match --tags --match 'aeg-v*' 2>$null

if ($gitVersionString -eq $version['BUILD_GIT_VERSION_STRING']) {
  exit 0
}

if ($exactGitTag -match $semVerMatch) {
  $version['TAGGED_RELEASE'] = $true
  $version['RESOURCE_BASE_VERSION'] = $Matches[1..3]
  $joinedVersion = $Matches[1..3] -join '.'

  $gitVersionString = $joinedVersion + @("-$($Matches[4])",'')[!$Matches[4]]
  $version['INSTALLER_VERSION'] = $joinedVersion
} else {
  $versionTagFound = $false
  foreach ($rev in (git -C $repositoryRootPath rev-list --tags='aeg-v*' 2>$null)) {
    $tag = git -C $repositoryRootPath describe --exact-match --tags --match 'aeg-v*' $rev 2>$null
    if ($tag -match $semVerMatch) {#
      $version['TAGGED_RELEASE'] = $false
      $version['RESOURCE_BASE_VERSION'] = $Matches[1..3]
      $version['INSTALLER_VERSION'] = ($Matches[1..3] -join '.')
      $versionTagFound = $true
      break;
    }
  }
  # No release tag to be found: the workbench version meson.build gives, so
  # that the resource still has one. Whether or not the
  # header written before has one, as what is read back from it is a string,
  # RESOURCE_BASE_VERSION's "3, 5, 1", which would be written back quoted
  if (-not $versionTagFound) {
    $mesonBuild = Get-Content -Raw (Join-Path $repositoryRootPath 'meson.build')
    if ($mesonBuild -match "\bworkbench_version\s*=\s*'(\d+)\.(\d+)\.(\d+)'") {
      $version['TAGGED_RELEASE'] = $false
      $version['RESOURCE_BASE_VERSION'] = $Matches[1..3]
      $version['INSTALLER_VERSION'] = ($Matches[1..3] -join '.')
    }
  }
}

$version['BUILD_GIT_VERSION_NUMBER'] = $gitRevision
$version['BUILD_GIT_VERSION_STRING'] = $gitVersionString

$version.GetEnumerator() | %{
  $type = $_.Value.GetType()
  $value = $_.Value
  $fmtValue = switch ($type) {
    ([string]) {"`"$value`""}
    ([int]) {$value.ToString()}
    ([bool]) {([int]$value).ToString()}
    ([object[]]) {$value -join ', '}
    default {
      Write-Host "no format known for type '$type' - trying default string conversion" -ForegroundColor Red
      {"`"$($value.ToString())`""}
    }
  }
  "`n#define $($_.Key) $($fmtValue)"
} | Out-File -FilePath $gitVersionHeaderPath -Encoding utf8
