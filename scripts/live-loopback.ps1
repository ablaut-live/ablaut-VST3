# End-to-end check against a real ablaut server: fetches a speaker token and a
# listener token for one channel, publishes a 440 Hz tone through the bridge
# and checks that it comes back.
#   .\scripts\live-loopback.ps1 https://voice.example.org/speak/<event>/<channel>
param([Parameter(Mandatory)][string]$SpeakerLink)
$ErrorActionPreference = "Stop"
$u = [Uri]$SpeakerLink
$parts = $u.AbsolutePath.Trim('/').Split('/')
$i = [Array]::IndexOf($parts, 'speak')
$event = $parts[$i + 1]; $channel = $parts[$i + 2]
$base = "$($u.Scheme)://$($u.Authority)"

$body = @{ eventSlug = $event; channelSlug = $channel; identity = "smoke-tx-$(Get-Random)"; canSubscribe = $false } | ConvertTo-Json
$tx = Invoke-RestMethod -Method Post -Uri "$base/api/livekit/speaker-token" -ContentType 'application/json' -Body $body
$body = @{ eventSlug = $event; channelSlug = $channel; identity = "smoke-rx-$(Get-Random)" } | ConvertTo-Json
$rx = Invoke-RestMethod -Method Post -Uri "$base/api/livekit/listener-token" -ContentType 'application/json' -Body $body
Write-Host "LiveKit: $($tx.url), room $($tx.roomName)"

$ErrorActionPreference = "Continue"
$root = Split-Path -Parent $PSScriptRoot
$bundle = Join-Path $root "build\Ablaut_artefacts\Release\VST3\Ablaut.vst3\Contents\x86_64-win"
& (Join-Path $root "build\Release\bridge_smoke.exe") $bundle $tx.url $tx.token $rx.url $rx.token
exit $LASTEXITCODE
