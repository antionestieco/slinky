$ErrorActionPreference='Stop'
$project = Split-Path -Parent $PSScriptRoot
Push-Location $project
try {
    $compiler='C:\Users\pandora\slinky_build_tools\bin\clang-cl.exe'
    foreach($case in @(@('bed_defense_test','bed-defense-test'),@('slider_values_test','slider-values-test'),@('numeric_profiles_test','numeric-profiles-test'))){
        & $compiler /nologo /EHsc /std:c++17 /Iinclude "tests\$($case[0]).cpp" "/Fe:build-fix\$($case[1]).exe" "/Fo:build-fix\$($case[1]).obj"
        if($LASTEXITCODE -ne 0){throw "Failed to compile $($case[0])"}
        & ".\build-fix\$($case[1]).exe"
        if($LASTEXITCODE -ne 0){throw "Failed $($case[0])"}
    }
} finally { Pop-Location }
