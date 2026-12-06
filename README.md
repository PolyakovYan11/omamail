# OmaMail

A keyboard-oriented mail client and Omarchy shell launcher using the current Omarchy theme.

## Current capabilities

Choose the Mail.ru or Gmail preset for automatic server configuration and a link to create an app password, or connect another provider with an IMAP-over-TLS server (usually port 993) and an SMTP server using implicit TLS (port 465) or STARTTLS (other ports, usually 587). Read the latest 50 messages plus up to 200 additional unread inbox messages as plain text and send a plain-text message. After a successful connection each account and password are stored in the system Secret Service keyring and restored on the next launch. If the keyring is unavailable, the application reports the error and the account remains available only for the current session. Gmail requires a Google app password and 2-Step Verification; some accounts cannot create app passwords. Providers may require an app password. OAuth, HTML, attachments, other folders, background synchronization and unread counts are not implemented. Sending does not save a copy to Sent. Opening a message marks it as read on the server. You can move a selected message to the server trash or mark all unread inbox messages as read for the active account. Both actions ask for confirmation.

Unread messages have a red dot in the list, and the bar widget shows a red dot while any saved inbox has unread messages. It connects to each saved IMAP server in the background using IDLE when available, and otherwise checks every two minutes. Use the widget popup to turn checking off or back on. Connection errors appear in its tooltip. Checking resumes when NetworkManager reports connectivity, with retries every minute after errors. The application also checks while its window is active and retries transient failures; click the connection status to reconnect manually.

## Build and test

Requires Qt 6, CMake, a C++ compiler, Python 3 and `secret-tool` (libsecret). Run `bin/test`, then `cmake --install build --prefix ~/.local`. The shell plugin is in `plugin/`.

| Shortcut | Action |
| --- | --- |
| Super+Ctrl+M | Open or focus OmaMail |
| Arrow keys, Enter | Navigate menus; Enter or Right opens a message, Up/Down scroll it, Left returns |
| Tab or Ctrl+Up/Down | Move between fields and buttons while composing |
| Ctrl+O | Connect an account |
| Ctrl+R | Refresh the inbox |
| Ctrl+N | Compose a message |
| Delete / Backspace | Move the selected message to trash |
| Ctrl+Shift+R | Mark all unread messages in the current inbox as read |
| F1 | Show shortcuts |
| Ctrl+Q | Quit |
