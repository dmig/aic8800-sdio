# aic8800-sdio

The wireless-next v6 submission implements SDIO FullMAC Wi-Fi for AIC8800D80
U02 and AIC8800D80N. It exposes station mode through cfg80211/nl80211 on
2.4 GHz and on 5 GHz when firmware advertises it. The original module handles
firmware loading, SDIO transport and the network interface.

This downstream tree adds AIC8801 support for the Transpeed T98 6K
(Allwinner H618) on Linux 7.3.8. The T98 uses a shared firmware loader and
a separate Bluetooth UART. Development and hardware observations here refer
to that board. D80/D80N runtime behavior remains unverified here. USB adapters,
AP mode and standalone distribution packages are outside the current scope.

## What changed

* [WLAN](drivers/net/wireless/aic/aic8800_fdrv) adapts the key callbacks,
  adds AIC8801 chip operations and configuration, and defers channel updates.
  Its module name is aic8800_fdrv. Only one implementation may be loaded.
* [BSP](drivers/net/wireless/aic8800_sdio/aic8800_bsp) boots shared firmware.
  WLAN takes a power vote before registering its SDIO driver. The BSP binds
  function 2 and temporarily uses function 1 during bootstrap. WLAN takes
  over function 1 after bootstrap. A device link orders removal. Changes also
  cover the clock cap, factory controls, failed probes and partial bus setup.
* [Bluetooth](drivers/net/wireless/aic8800_sdio/aic8800_btlpm) uses H4 over
  UART via serdev at 1.5 Mbaud. The module retains the aic8800_btlpm name.
  Host wake observation is diagnostic. Firmware low-power mode remains off.
* Suspend drains commands and scans within a shared 600 ms budget, propagates
  power errors and checks pending commands before runtime sleep. Active scans
  are cancelled while firmware can still confirm cancellation. A locally
  rejected disconnect restores the previous connection state and key flag.

## Building the T98 modules

Use a **fully built matching ARM64 kernel** with its source tree, .config,
generated headers and Module.symvers available. The tested configuration comes
from the arch-h618 WFI1 candidate. The original kernel needs the
[H4 export](integration/0002-hci-uart-export-h4-registration.patch) built into
its HCI UART implementation. Stock headers alone are insufficient.

Enable MMC, cfg80211, firmware loading, CRYPTO_LIB_MD5, RFKILL, OF, GPIO,
BT_HCIUART with H4 and serdev, and the built-in serial device bus and TTY
bridge. The radio configuration includes

```text
CONFIG_AIC_SDIO_WLAN_SUPPORT=m
CONFIG_AIC8800_WLAN_SUPPORT=m
CONFIG_AIC8800_SDIO_SUPPORT=y
CONFIG_AIC8800_BTLPM_SUPPORT=m
CONFIG_AIC8800_BTLPM_SERDEV=m
CONFIG_AIC_FW_PATH="/lib/firmware/aic8800_sdio"
```

With Bash, GNU make, an aarch64-linux-gnu GCC toolchain and distcc installed,
choose a new output directory. Set DISTCC_HOSTS=localhost for local compilation
or leave it unset for automatic discovery.

```bash
./build-modules /path/to/kernel/out ../radio-build 16
find ../radio-build -name '*.ko'
```

Expect aic8800_bsp.ko, aic8800_fdrv.ko and aic8800_btlpm.ko. The helper
only compiles. Match vermagic and kernel symbol versions before deployment.
Board DT, power sequencing, firmware packages and boot recovery belong to
arch-h618. The T98 uses fw_patch_table_u03.bin, fw_adid_u03.bin,
fw_patch_u03.bin, fmacfw.bin, fmacfw_patch.bin and aic_userconfig.txt
under aic8800_sdio/. Firmware is distributed separately.

## Hardware findings and open work

**Roaming and reassociation need hardware testing (deferred).** This requires
a second access point with the same SSID and security settings, a distinct
BSSID and a way to trigger a handoff. Test successful, failed and cancelled
reassociation, then verify the selected BSSID and data flow after each case.
A reconnect to a single AP does not cover this path.

The 0015 candidate associated on 5 GHz and passed WLAN data and Bluetooth
echo checks. A forced function-1-first probe retried during bootstrap and
hit a timeout and IRQ conflict. Use normal startup order.

A one-shot allocation failure preserved the association and traffic, while
iwd reported disconnection. The next iwd request never reached the callback.
The 2026-12-31 integrated Linux 7.3.8 test passed three F1 rebinds with
iwd active, with one station and matching data after each. Two stopped-iwd
rebinds also recovered. The third stopped-iwd rebind failed with an SDIO
power-wake timeout and command timeout. A traced one-shot disconnect rejection
confirmed driver rollback, but iwd still reported disconnection. Bluetooth
echoes worked before and after the tests, while continuous probes reset during
F1 rebind. After a cold power cycle, three more stopped-iwd F1 rebinds passed
without an SDIO timeout; the continuous Bluetooth probe reset again, while a
standalone three-packet check passed. A Bluetooth-only board HCI capture
reproduced the disconnect without touching F1; the peer sent
`Remote User Terminated Connection (0x13)` after four echo replies. The
Bluetooth continuity failure is therefore not evidence of an F1 regression;
peer-side tracing is still needed. F2 supplier removal unbound F1 before F2
and left no wiphy. The original BSP then called the shared deinit helper after
F1 had cleared the `sdiodev->dev` driver data, producing
`aicwf_sdio_func_deinit, bus_if is null`. Commit `08bbf45` guards that call
with the same `bus_if` ownership check used by the cleanup path. The exact
`aicqual1` modules built successfully, and four F2 removal runs with the
guarded BSP passed: all preserved F1-before-F2 unbind order and omitted the
diagnostic, with no kernel warning, KASAN report, Oops or panic. The candidate
was installed on the test board with the original BSP saved at
`/root/aic8800_bsp.ko.before-f2-guard-20261231`; after reboot both functions,
Wi-Fi, Ethernet and Bluetooth recovered. A short Bluetooth probe immediately
after one F2 removal returned one echo then reset. In a later HCI-captured
F2 run, the post-removal probe passed 3/3; the peer then sent
`Remote User Terminated Connection (0x13)`. This matches the earlier
peer-close evidence, but does not explain why the peer ends the link.
Continuous Bluetooth continuity remains unqualified. A bounded WLAN transfer
across three suspend/resume cycles passed with the guarded BSP and unchanged
FDRV/BTLPM pair. Only `aic8800_bsp.ko` was replaced for the F2 teardown test;
the installed FDRV and BTLPM modules were kept unchanged. See the
[dated qualification report](https://github.com/dmig/arch-h618/blob/main/docs/development/aic8801-qualification-results-2026-12-31.md).
See the [hardware report](https://github.com/dmig/arch-h618/blob/main/docs/development/aic8801-v6-disconnect-removal-results-2026-12-31.md)
in the companion tree when published.

## References

* [Wireless-next v6 cover letter](https://lore.kernel.org/r/cover.1797474519.git.yanli.yang@bedmex.com)
  by Zhirun Liu, posted by Yanli Yang. The first three commits preserve the
  mail authorship and sign-offs. Tag `wireless-next-v6` marks the extracted
  baseline. [Integration files](integration) preserve the cover letter and
  hunks for shared kernel files outside this driver. They target the original
  submission base, not a complete downstream kernel series.
* [MiniMyth2 patch 3401](https://github.com/warpme/minimyth2/blob/5d6e7e64dd0ee27c543cb43ebaf932401f24288c/script/kernel/linux-7.3/files/3401-net-wireless-backport-aic8800-sdio-v2026_0123_5f7be68d-mm2.patch)
  by Piotr Oniszczuk supplied the BSP, Bluetooth and parent build files.
  Line endings were normalized. The vendor WLAN implementation was omitted.
* [Earlier RFC v4](https://lore.kernel.org/r/cover.1787991457.git.yanli.yang@bedmex.com)
  and vendor code informed AIC8801 radio settings.
* [arch-h618](https://github.com/dmig/arch-h618) supplies the T98 changes
  from kernel/patches/wifi, kernel/patches/bluetooth/serdev and
  kernel/candidates/aic-v6 (0004 through 0015). Board-only MMC, DMA and
  UART changes remain there.

See [COPYING](COPYING) for GPLv2. Preserve individual file notices and
alternative license terms in binding schemas.

## Related driver work

The following changes adapt work by Petro Yakovyshyn in the AIC8800DC
USB driver. The interface change also credits Görkem Gün. These ports
postdate the 0015 hardware observations above.

* [Interface registration](https://github.com/Kiborgik/aic8800dc-linux-patched/commit/2ea82bc)
  takes RTNL and then the wiphy mutex during probe. The SDIO port also skips
  default station creation if userspace already populated the VIF list.
  Repeat F1 with iwd active and stopped to check both orders.
* [Key API detection](https://github.com/Kiborgik/aic8800dc-linux-patched/commit/ca40056)
  checks the target cfg80211 header for enum nl80211_key_type and keeps
  the boolean callbacks for 7.3. Confirm the enum branch against 7.4.
* [Roaming](https://github.com/Kiborgik/aic8800dc-linux-patched/commit/eadf4b5)
  keeps a requested reassociation pending across the old AP departure,
  distinguishes firmware roaming from a host request, and ignores results
  after cancellation. See [deferred hardware testing](#hardware-findings-and-open-work).
