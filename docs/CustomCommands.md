# Custom commands

Custom commands let you run an external program or script while viewing an image. You can use them to open the image in an editor, convert it with a command-line tool, or run a script of your own.

## Add and run a command

1. Open **Settings → Commands** and choose **Add**.
2. Enter a **Name** for the menu and a **Program** to run. Use **Browse** to select an executable, or enter its path or a program name available on your system's PATH. On macOS, Browse can also select an app bundle and configure it to launch through `/usr/bin/open`.
3. Enter the **Arguments** the program should receive. New commands start with `%FilePath%`, which qView replaces with the full path to the open image. Write it exactly as shown. Quotes around the placeholder are optional, even when the image path contains spaces. Use double quotes around literal arguments containing spaces, such as `"C:\My Scripts\edit.ps1"`. Remove the placeholder if your command doesn't need the path. You can add it back with **Insert Placeholder → File Path**.
4. Optionally assign a keyboard shortcut or enable **Prompt for confirmation before running**. Choose **OK** in the command dialog, then save your settings.

With an image open, choose your command from **File → Commands**, the **Commands** submenu in the right-click menu, or its assigned keyboard shortcut. External programs start in the image's folder, so use absolute paths for scripts or other files stored elsewhere. qView reports errors that prevent an external program from starting. It leaves the program running independently and does not wait for it to finish or check its exit code or output. If a program starts but fails during its work, try running it from a terminal to see its output.

## Built-in scripting

[SimpScript](https://github.com/jdpurcell/SimpScript) is a scripting language designed by [@jdpurcell](https://github.com/jdpurcell) with qView in mind. qView can run SimpScript directly. To create a script command, enter one of these keywords in **Program**.

| Program | What to enter |
| --- | --- |
| `@ScriptText` | Paste the script into the **Script** field. |
| `@ScriptFile` | Enter the path to a UTF-8 script in the **Script File** field. Paths with spaces need no quotes, and relative paths resolve from the open image's folder. |

Selecting a `.simp` file with **Browse** fills in `@ScriptFile` and the path automatically. qView reads the file each time you run the command.

For each example below, use the heading as the command name, set **Program** to `@ScriptText`, and paste the code into **Script**. `app.setSetting` stages changes for the duration of the script, and `app.getSetting` can read them back immediately. qView saves and applies the changes after the script finishes successfully. If the script fails, qView discards its staged changes.

### Toggle Smooth Scaling

```text
var mode = app.getSetting("smoothscalingmode")
var newMode = when mode = 0 then 1 else 0
app.setSetting("smoothscalingmode", newMode)
window.showMessage("Changed smooth scaling: " + (when newMode = 0 then "Disabled" else "Bilinear"))
```

This switches **Disabled** (`0`) to **Bilinear** (`1`) and switches any other mode, including **Expensive**, to **Disabled**. Open an image and zoom in to see the difference when you run the command.

### Window settings

`window.getSetting` reads the invoking window's current value, and `window.setSetting` changes only that window. Both support `sortmode`, `sortdescending`, and `stickyzoom`. Scripts can read their staged window changes immediately. qView applies them after successful execution, after applying any app-wide changes from the same script.

#### Cycle Sort Mode

```text
var mode = (window.getSetting("sortmode") + 1) % 6
window.setSetting("sortmode", mode)
var name =
... when mode = 0 then "Name"
... when mode = 1 then "Date Modified"
... when mode = 2 then "Date Created"
... when mode = 3 then "Size"
... when mode = 4 then "Type"
... else "Random"
window.showMessage("Changed sort mode: " + name)
```

This cycles through **Name**, **Date Modified**, **Date Created**, **Size**, **Type**, and **Random**, then wraps back to **Name**.

#### Toggle Sort Direction

```text
var descending = not window.getSetting("sortdescending")
window.setSetting("sortdescending", descending)
window.showMessage("Changed sort direction: " + (when descending then "Descending" else "Ascending"))
```

## External script examples on Windows, macOS, and Linux

It's strongly recommended to use qView's built-in scripting support to update settings. If you need to update settings from an external script, the examples below show how to do so with PowerShell or a shell script.

These commands toggle smooth scaling between **Disabled** and **Bilinear**. Any value other than Disabled, including Expensive, switches to Disabled first.

Use **Toggle Smooth Scaling** as the command name. These scripts don't use the image path, so remove the default `%FilePath%` from **Arguments**. Keep an image open when running the command and zoom in to see the difference.

### Windows

Save this as `ToggleSmoothScaling.ps1`.

```powershell
$ErrorActionPreference = 'Stop'
$key = 'HKCU:\SOFTWARE\qView\qView-JDP\options'

# Read the current setting.
$value = Get-ItemPropertyValue -LiteralPath $key -Name 'smoothscalingmode'

# Choose the new value.
$newValue = if ($value -eq '0') { '1' } else { '0' }

# Save the setting.
Set-ItemProperty -LiteralPath $key -Name 'smoothscalingmode' -Value $newValue

# Tell qView to reload its settings.
$reloadEvent = $null
if ([System.Threading.EventWaitHandle]::TryOpenExisting('Local\qView.ReloadSettings', [ref]$reloadEvent)) {
    [void]$reloadEvent.Set()
    $reloadEvent.Dispose()
}
```

Set **Program** to `powershell.exe` and **Arguments** to the following, replacing the example path with the full path to your script.

```text
-NoProfile -ExecutionPolicy Bypass -File "C:\Scripts\ToggleSmoothScaling.ps1"
```

### macOS

Save this as `ToggleSmoothScaling.sh`.

```sh
#!/bin/sh
set -eu

domain=com.qview.qView-JDP
key=options.smoothscalingmode

# Read the current setting.
value=$(/usr/bin/defaults read "$domain" "$key")

# Choose the new value.
case "$value" in
    0) new_value=1 ;;
    *) new_value=0 ;;
esac

# Save the setting.
/usr/bin/defaults write "$domain" "$key" -int "$new_value"

# Tell qView to reload its settings.
/usr/bin/notifyutil -p com.interversehq.qView.ReloadSettings
```

Make the script executable with `chmod +x /path/to/ToggleSmoothScaling.sh`. Set **Program** to the script's full path and leave **Arguments** empty.

### Linux

Save this as `ToggleSmoothScaling.sh`.

```sh
#!/bin/sh
set -eu

config=${1:-"${XDG_CONFIG_HOME:-$HOME/.config}/qView/qView-JDP.conf"}
tmp=$(mktemp "$config.XXXXXX")
trap 'rm -f -- "$tmp"' EXIT

# Read and update only the setting under [options].
if ! awk '
    /^[[:space:]]*\[/ {
        in_options = ($0 ~ /^[[:space:]]*\[options\][[:space:]]*$/)
    }
    in_options && /^[[:space:]]*smoothscalingmode[[:space:]]*=/ {
        # Read the current setting.
        value = $0
        sub(/^[^=]*=[[:space:]]*/, "", value)
        sub(/[[:space:]]*$/, "", value)

        # Choose the new value.
        new_value = (value == "0" ? 1 : 0)
        $0 = "smoothscalingmode=" new_value
        found++
    }
    { print }
    END { if (found != 1) exit 1 }
' "$config" > "$tmp"; then
    printf '%s\n' 'Expected one smoothscalingmode entry under [options].' >&2
    exit 1
fi

# Save the setting.
mv -- "$tmp" "$config"

# Tell qView to reload its settings.
if command -v gdbus >/dev/null 2>&1; then
    gdbus emit --session --object-path /com/interversehq/qView \
        --signal com.interversehq.qView.ReloadSettings
fi
```

Make the script executable with `chmod +x /path/to/ToggleSmoothScaling.sh`. Set **Program** to the script's full path and leave **Arguments** empty for the default config location.

If you use an AppImage portable config directory, enter the full path to `qView-JDP.conf` in **Arguments**. For example, if your AppImage is at `/home/alex/My Apps/qView.AppImage`, enter:

```text
"/home/alex/My Apps/qView.AppImage.config/qView/qView-JDP.conf"
```

Replace the example path with your own. Keep the double quotes if the path contains spaces. You can also use **Arguments** this way for any other custom config location.

The script uses `awk` to edit the setting. Live reload uses `gdbus` on your desktop session bus. If `gdbus` is unavailable, switch away from qView and back after running the command.
