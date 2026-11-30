# Runtime registry probe

`registry_probe.cpp` is a Windows-only, opt-in test mod for the installed
EmblemWeave runtime. It verifies the paths the native `registry_module_test`
cannot exercise through the real host: a missing interface, an incompatible
minimum version, a conflicting registration, provider-wide withdrawal, the
generation change, and the NXP consumer's behaviour after withdrawal.

It is not part of a normal build. Build the provider, consumer and probe:

```powershell
cmake -S Trinity -B Trinity/build -DTRINITY_BUILD_EXAMPLES=ON -DTRINITY_BUILD_RUNTIME_PROBE=ON
cmake --build Trinity/build --target registry_provider_example registry_consumer_example registry_runtime_probe
```

Copy the three DLLs into ordinary mod folders under the runtime's `mods`
directory. The probe must init after the provider, and the consumer must be
present before the probe runs. For example:

```text
mods\ARegistryProvider\exefs\TrinityRegistryProvider.dll
mods\MRegistryProbe\exefs\TrinityRegistryProbe.dll
mods\ZRegistryConsumer\exefs\TrinityRegistryConsumer.dll
```

The probe waits 120 frames after its `nxmod_init` so the host has called every
mod's delayed initialization. It then expects this exact sequence:

1. the consumer status is `3` (ready) with three characters;
2. `example.provider.missing` and version 2 of the roster lookup return null;
3. a version-2 conflicting registration returns `TRINITY_REGISTRY_ERR_CONFLICT`;
4. `registry_provider_withdraw` returns `TRINITY_REGISTRY_OK` (0);
5. the interface is no longer discoverable;
6. the consumer re-probes to status `1` (provider missing) with count `0`;
7. the generation increased.

Expected log line:

```text
mods: MRegistryProbe/TrinityRegistryProbe.dll: RUNTIME REGISTRY PASS: table=1 consumer-before=3/3 missing=1 incompatible=1 conflict=-5 withdraw=0 lookup-after=1 consumer-after=1/0 generation=1->2
```

Run EmblemWeave headless from the play folder with a bounded deadline:

```text
NXRT_DIAG_WATCHDOG_SECONDS=3600 NXRT_LAUNCHER_DIR=<engine>\fefw-recomp \
  fefw.exe --ini fefw.ini --headless --max-seconds 20
```

The probe withdraws the example provider, so remove the test folders after the
session. It does not test the game's UI, a gameplay button, or a third-party
mod's interfaces. See [docs/REGISTRY.md](../../docs/REGISTRY.md) section 13 and
[docs/evidence/emblemweave-registry-runtime.log](../../docs/evidence/emblemweave-registry-runtime.log).