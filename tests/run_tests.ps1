param([string]$Compiler = "g++")
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$output = Join-Path $repoRoot ".build\tests"
New-Item -ItemType Directory -Path $output -Force | Out-Null
$source = Join-Path $repoRoot "HidroponikESP32_V2"

& $Compiler -std=c++17 -Wall -Wextra -Werror "-I$source" `
  "$source\model.cpp" "$source\controller.cpp" "$source\tinyml_dosing.cpp" "$source\fuzzy.cpp" "$source\dosing_diagnostics.cpp" `
  "$PSScriptRoot\v2_controller_test.cpp" -o "$output\v2_controller_test.exe"
if ($LASTEXITCODE -ne 0) { throw "V2 controller test compilation failed" }
& "$output\v2_controller_test.exe"
if ($LASTEXITCODE -ne 0) { throw "V2 controller tests failed" }

& $Compiler -std=c++17 -Wall -Wextra "-I$PSScriptRoot\stubs" "-I$source" `
  "$source\https.cpp" "$PSScriptRoot\https_test.cpp" -o "$output\https_test.exe"
if ($LASTEXITCODE -ne 0) { throw "HTTP test compilation failed" }
& "$output\https_test.exe"
if ($LASTEXITCODE -ne 0) { throw "HTTP tests failed" }

& $Compiler -std=c++17 -Wall -Wextra -Werror "-I$PSScriptRoot\stubs" "-I$source" `
  "$source\ads1115.cpp" "$PSScriptRoot\ads1115_test.cpp" -o "$output\ads1115_test.exe"
if ($LASTEXITCODE -ne 0) { throw "ADS1115 test compilation failed" }
& "$output\ads1115_test.exe"
if ($LASTEXITCODE -ne 0) { throw "ADS1115 tests failed" }

node "$PSScriptRoot\v2_contract_test.mjs"
if ($LASTEXITCODE -ne 0) { throw "V2 contract tests failed" }
