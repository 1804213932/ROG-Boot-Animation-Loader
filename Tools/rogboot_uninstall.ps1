<# Convenience wrapper: same as rogboot_deploy.ps1 -Action Uninstall. Keeps Microsoft files untouched. #>
$scripts = Join-Path $PSScriptRoot "rogboot_deploy.ps1"
& $scripts @args
exit $LASTEXITCODE
