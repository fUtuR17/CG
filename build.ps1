param([string]$Configuration = 'Debug')
$ErrorActionPreference = 'Stop'
$env:VSLANG = '1033'
$projectRoot = $PSScriptRoot
$vsRoot = 'C:\Program Files\Microsoft Visual Studio\18\Community'
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    & "$vsRoot\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
}
$cmake = "$vsRoot\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ninja = "$vsRoot\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
$buildRoot = Join-Path $projectRoot 'build-debug'
$configureArgs = @('-S', $projectRoot, '-B', $buildRoot, '-G', 'Ninja',
    "-DCMAKE_MAKE_PROGRAM=$ninja", "-DCMAKE_BUILD_TYPE=$Configuration",
    '-DVulkan_INCLUDE_DIR=C:/Users/Redmi/Vulkan/Include',
    '-DVulkan_LIBRARY=C:/Users/Redmi/Vulkan/Lib/vulkan-1.lib',
    '-DGLSLC_FOUND=C:/Users/Redmi/Vulkan/Bin/glslc.exe')
# Use the existing dependencies when building on this computer; otherwise FetchContent downloads them.
$dependencyRoot = 'C:\Users\Redmi\C++\CG\lab1\vulkan-starter-app\build-debug\_deps'
foreach ($dependency in @('glfw', 'glm', 'imgui', 'vk-bootstrap', 'vulkanmemoryallocator')) {
    $sourceRoot = Join-Path $dependencyRoot "$dependency-src"
    if (Test-Path -LiteralPath $sourceRoot) {
        $configureArgs += "-DFETCHCONTENT_SOURCE_DIR_$($dependency.ToUpper())=$sourceRoot"
    }
}
& $cmake @configureArgs
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed' }
& $cmake --build $buildRoot --parallel 4
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
