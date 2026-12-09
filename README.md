# OmaMail

![OmaMail with sample messages](docs/screenshot.png)

A keyboard-oriented desktop mail client and bar widget for Omarchy. OmaMail follows the current Omarchy theme and supports multiple IMAP/SMTP accounts.

[Русская версия](README.ru.md)

## What it does

- Connect up to 16 accounts, with presets for Mail.ru, Gmail and Yandex Mail and manual IMAP/SMTP settings.
- Read mail (HTML is converted to plain text), send messages with Cc/Bcc and attachments, reply, reply to all, forward, switch folders, search the current folder, move or archive messages, mark them read or unread, star them, and move them to trash.
- Switch accounts from the sidebar. The bar widget shows a dot when any saved inbox has unread messages.
- Store account credentials in the system Secret Service keyring and reconnect after a network interruption.

OmaMail is an early release. It loads the newest 50 messages plus up to 200 additional unread messages or search hits from the open folder; it warns if more unread messages are omitted. The reader shows plain text; HTML mail is converted to plain text without images or formatting. Messages up to 40 MB are opened, and attachments up to 25 MB can be saved or sent; larger messages are rejected before the body is downloaded. Saving drafts and OAuth are not implemented. Opening a message marks it as read on the server. A sent message is copied to the server's Sent folder when the server exposes one. Trash and mark-all actions ask for confirmation and change the server mailbox; deleting a message that is already in the trash removes it permanently.

The bar widget checks saved accounts in the background. It uses IMAP IDLE when both the server and Python support it, and otherwise checks every two minutes. You can turn checking off in the widget's menu. Connection problems appear in its tooltip.

## Install on Omarchy / Arch Linux

OmaMail is currently installed from source; it is not an official Omarchy package. The commands below install it for the current user.

1. Install the build and runtime dependencies:

   ```bash
   sudo pacman -S --needed base-devel cmake git nodejs python libsecret qt6-base qt6-declarative qt6-svg qt6-wayland
   ```

2. Clone, build, test and install the app:

   ```bash
   git clone https://github.com/PolyakovYan11/omamail.git
   cd omamail
   bin/test
   cmake --install build --prefix "$HOME/.local"
   ```

   Open **OmaMail** from the app launcher, or run `omamail`. The Omarchy session must have `~/.local/bin` in `PATH`, as it normally does.

3. To add the optional bar widget, run from the cloned repository:

   ```bash
   install -d "$HOME/.config/omarchy/plugins/local.omamail/i18n"
   install -m 644 plugin/manifest.json plugin/BarWidget.qml plugin/Service.qml plugin/qmldir plugin/Tooltip.js "$HOME/.config/omarchy/plugins/local.omamail/"
   install -m 644 plugin/i18n/*.json "$HOME/.config/omarchy/plugins/local.omamail/i18n/"
   omarchy plugin validate "$HOME/.config/omarchy/plugins/local.omamail"
   omarchy bar put local.omamail --section right
   omarchy restart shell
   ```

   Restarting the shell briefly reloads the bar and other Omarchy shell components. The app can be used without the widget.

4. Optionally add a shortcut in `~/.config/hypr/bindings.lua` after checking that the combination is free with `omarchy menu keybindings --print`:

   ```lua
   o.bind("SUPER + CTRL + M", "OmaMail", { launch = "omamail", focus = "^omamail$" })
   ```

   Run `hyprctl reload` and `hyprctl configerrors` after editing. Choose another combination if it is already in use.

## Connect an account

Choose **Add account**, select a provider and enter the full email address and app password. The Mail.ru, Gmail and Yandex Mail presets include links to create app passwords. Google requires 2-Step Verification and may not offer app passwords for some work, school or Advanced Protection accounts; OmaMail does not currently support Google OAuth. For Yandex, enable IMAP access for mail clients and app passwords in the Yandex Mail settings. For another provider, enter its IMAP-over-TLS and SMTP TLS settings.

Credentials and account configuration are saved together in the system keyring, not in this repository or a plain-text settings file. If the keyring is unavailable, the app reports the error and the account is available only for the current session.

## Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| Arrow keys, Enter | Navigate menus; Enter or Right opens a message, Up/Down scroll it, Left returns |
| Tab, Ctrl+Up/Down or Shift+Up/Down | Move between fields and buttons while composing |
| Ctrl+Enter / Esc | Send / close the compose window |
| Ctrl+O | Add an account |
| Ctrl+R | Refresh the current folder |
| Ctrl+N | Compose a message |
| Ctrl+F | Search the current folder; Esc clears the search |
| R / G / F | Reply, reply to all, forward the selected message |
| M / A | Move the message to a folder; archive it |
| U / S | Toggle read/unread; star the message |
| Delete / Backspace | Move the selected message to trash |
| Ctrl+Shift+R | Mark all unread messages in the current folder as read |
| F1 | Show shortcuts |
| Ctrl+Q | Quit |

## Development

Run `bin/test` to build and execute the Qt and Python tests offscreen. The tests use fake accounts and mail servers. No real messages are modified by the test suite.

## License

[MIT](LICENSE). The app includes starter files from the Omarchy app templates, also under the MIT license.
