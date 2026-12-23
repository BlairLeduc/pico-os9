# An additional permission, for the radio's driver

pico-os9 is under the GNU General Public License, version 3 ([`LICENSE`](LICENSE)).
This is an additional permission under section 7 of that licence.

> If you modify this Program, or any covered work, by linking or combining it with
> cyw43-driver (or a modified version of that library), containing parts covered by the
> terms of cyw43-driver's `LICENSE.RP`, the licensors of this Program grant you additional
> permission to convey the resulting work. Corresponding Source for a non-source form of
> such a combination shall include the source code for the parts of cyw43-driver used as
> well as that of the covered work, but need not include source code for the firmware
> images for the radio chip that cyw43-driver carries, which are supplied only as binary
> data.

"This Program" is pico-os9. "cyw43-driver" is the library at
<https://github.com/georgerobotics/cyw43-driver>, with those firmware images.

The permission covers only what pico-os9's own copyright holder can license. It gives
none for anyone else's work ([`THIRD-PARTY.md`](THIRD-PARTY.md)), and none under
cyw43-driver's licence, which still holds: a firmware file with the driver in it may be
used and passed on only with Raspberry Pi's chips.

As section 7 says, you may remove this permission from your copy. Without the driver
(`-DPICO_OS9_WIFI=OFF`) it is not needed.
