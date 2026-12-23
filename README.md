# Riva WoA Button Driver

Experimental driver for the hardware buttons (Power, Volume Up, Volume Down) of the **Xiaomi Redmi 5A (riva)** running Windows on ARM.

> **For the Redmi 5A only. Do not use it on any other device.**
>
> **Status (v0.2.0):** reported working on one Redmi 5A.

## Try the other driver first

Install the `RivaButtons` driver from the standard Riva driver package first. **Only use this driver if that one gives an error**, for example `KMODE_EXCEPTION_NOT_HANDLED`. Remove the other driver before installing this one (step 4), because both use the same device and file name.

## Warnings

- The driver accesses GPIO and power-chip (PMIC) registers. A BSOD or boot loop is possible.
- Test signing must be enabled.
- Importing `trust.reg` makes Windows trust a test certificate. Only use files from a source you trust.
- Back up your data. Use at your own risk.

## Requirements

- Redmi 5A with Windows on ARM already installed and booting through `Mu-riva.img` (see [Credits](#credits))
- TWRP, `adb` and `fastboot`
- A Windows PC with PowerShell run as **Administrator**

## Install

1. Download `RivaButtons-driver.zip` from **Releases** into your `platform-tools` folder, then extract it:

```powershell
mkdir buttons -Force
tar -xf RivaButtons-driver.zip -C buttons
dir buttons
```

You should see `RivaButtons.inf`, `RivaButtons.sys`, `rivabuttons.cat`, `RivaButtons.cer` and `trust.reg`.

2. Boot the phone into TWRP and expose userdata over USB:

```powershell
.\adb shell "nohup sh -c 'sleep 2; setprop sys.usb.config none; sleep 1; echo 0 > /sys/class/android_usb/android0/enable; echo /dev/block/bootdevice/by-name/userdata > /sys/class/android_usb/android0/f_mass_storage/lun/file; echo mass_storage,adb > /sys/class/android_usb/android0/functions; echo 1 > /sys/class/android_usb/android0/enable' >/dev/null 2>&1 &"
```

3. Wait 10 seconds. Run `diskpart`, then `list volume`, `select volume <number of WINRIVA>`, `assign letter=X`, `exit`.

4. If an older `rivabuttons.inf` is listed, remove it using its `oemN.inf` name:

```powershell
dism /Image:X:\ /Get-Drivers
dism /Image:X:\ /Remove-Driver /Driver:oemN.inf
```

5. Import the certificate and add the driver, one line at a time:

```powershell
reg load HKLM\RIVASW X:\Windows\System32\config\SOFTWARE
reg import buttons\trust.reg
reg unload HKLM\RIVASW
dism /Image:X:\ /Add-Driver /Driver:buttons\RivaButtons.inf
```

Always run `reg unload`, even if the import fails.

6. Boot Windows:

```powershell
mountvol X: /p
.\adb reboot bootloader
.\fastboot boot Mu-riva.img
```

## Buttons

| Button | HID usage sent | Source |
|---|---|---|
| Volume Up | Volume Increment (`0xE9`) | GPIO91 |
| Volume Down | Volume Decrement (`0xEA`) | PMIC status, bit 1 |
| Power | System Power Down (`0x81`) | PMIC status, bit 0 |

What Power does should follow the Windows Power Options setting. Save your work before testing it. This package does not provide audio.

## Troubleshooting

Go back to TWRP, mount userdata as `X:`, and read the log:

```powershell
type X:\RivaButtonsDiag.txt
```

| Log line | Meaning |
|---|---|
| `DriverEntry` | Driver loaded |
| `map gpio=1 arbiter=1` | Hardware regions mapped |
| `PON status 0x..` | Power chip can be read |
| `PMIC read refused` | Only Volume Up will work |

The log does not record individual button presses. To uninstall, remove `rivabuttons.inf` as shown in step 4.

## Build from source

Open **Actions → build → Run workflow**, then download the `RivaButtons-driver` artifact. Each build creates a new certificate, so import its `trust.reg` again.

## Hardware notes

ACPI ID `ACPI\RIVA0001`, Volume Up on GPIO91 (active low), SPMI arbiter `0x200F000`, observer channel `0x2C00000`.

## Credits

Thank you to [skglab-dev/woa-riva](https://github.com/skglab-dev/woa-riva) and its contributors for the guide to running Windows on ARM on the Redmi 5A: [Alternative partition guide](https://github.com/skglab-dev/woa-riva/blob/main/guide/1-altpartition.md). This project builds on that work.
