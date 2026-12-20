<# Convenience wrapper: same as rogboot_deploy.ps1 -Action Install. Read docs/INSTALL_GUIDE.md first. #>
$scripts = Join-Path $PSScriptRoot "rogboot_deploy.ps1"
& $scripts @args
exit $LASTEXITCODE
