# Working on aic8800-sdio

Read README.md before editing. Treat wireless-next-v6 as the original mailing
list baseline. Keep new changes in focused commits. Preserve authors, sign-offs
and source links when porting patches. Edit the sources under drivers/net/wireless.
The integration directory holds kernel-side changes and provenance.

## Build

Start in the repository root. Set KERNEL_OUT to a fully compiled matching
T98 ARM64 kernel output. On the original workstation the WFI1 example is
/tmp/t98-wfi1-build/out. Verify the release and configuration before using it.

```bash
cat "$KERNEL_OUT/include/config/kernel.release"
grep '^CONFIG_AIC' "$KERNEL_OUT/.config"
export DISTCC_HOSTS=${DISTCC_HOSTS:-+zeroconf}
distcc --show-hosts
work=$(mktemp -d)
set -o pipefail
./build-modules "$KERNEL_OUT" "$work/modules" 16 2>&1 | tee "$work/build.log"
find "$work/modules" -name '*.ko' -exec modinfo -F vermagic {} \;
```

Expect successful MODPOST and all three modules. Review new warnings, especially
in changed files. Build copies are disposable. Make edits in the checkout.
Use a new destination for each build. Do not commit objects, firmware or lab logs.

## Hardware work

Use Ethernet management and UART capture for radio tests. Identify SDIO functions
by modalias and driver, and resolve the current station by PHY and ifindex.
Record both iwd state and kernel association. Check traffic over the selected
interface and Bluetooth independently. Use XXH3 for repeat data comparisons.
Keep firmware power votes balanced. Never force module removal or manually
bind function 2 during bootstrap. Keep test-only fault injection out of main.
Report build, boot and hardware outcomes separately.
