param(
    [string[]]$Files = @(
        'E:\Frontline Attack DECOMB\bin\FA.exe',
        'E:\Frontline Attack DECOMB\bin\FA.ex1',
        'E:\Frontline Attack DECOMB\bin\FA.ex2',
        'E:\Frontline Attack DECOMB\bin\config.exe'
    ),
    [string]$ProjectDir = 'E:\Frontline Attack DECOMB\ghidra_proj',
    [string]$ProjectName = 'FrontlineAttack',
    [string]$ScriptPath = 'E:\Frontline Attack DECOMB\scripts',
    [string]$OutDir = 'E:\Frontline Attack DECOMB\analysis',
    [string]$LogSuffix = 'main'
)

$env:JAVA_HOME = 'C:\Program Files\Microsoft\jdk-25.0.5.103-hotspot'
$ghidra = 'E:\ghidra\support\analyzeHeadless.bat'

$argsList = @(
    $ProjectDir,
    $ProjectName,
    '-import'
) + $Files + @(
    '-overwrite',
    '-analysisTimeoutPerFile', '3600',
    '-scriptPath', $ScriptPath,
    '-postScript', 'ExportRecon.java', $OutDir,
    '-log', (Join-Path $OutDir "ghidra_headless_$LogSuffix.log"),
    '-scriptlog', (Join-Path $OutDir "ghidra_script_$LogSuffix.log")
)

& $ghidra @argsList *> (Join-Path $OutDir "headless_console_$LogSuffix.txt")
exit $LASTEXITCODE
