# User Guide

CommLink is a desktop tool for testing network communication. It can act as a client, a server, or both at once, over TCP, UDP, WebSocket and HTTP, and it keeps a record of everything sent and received.

For build steps, see the [Quick Start](quick-start.md).

## The Window

The window has two sides, separated by a draggable splitter.

**Left side: controls**, from top to bottom:

| Panel | Purpose |
|---|---|
| **Workspace** | Save and open named setups; open **Options** and **Replay** |
| **Client Configuration** | Connect to a remote server, or open **TCP Invite…** |
| **Server Configuration** | Run your own server and choose where messages are sent |
| **Network Info** | This machine's network interfaces and addresses |
| **Message Composition** | Write a payload, choose its format, and send it |

**Right side: results**

- **Messages & Logs** tabs:
  - **Client Received**: what your client received
  - **Server Received**: what your server received
  - **Sent**: what you sent
  - **All Messages**: everything in one stream
  - **Logs**: connection events and errors
  - **History**: searchable record of past messages, kept between runs
  - **Traffic**: per-message inspection of the original bytes
- **Connection Status**, at the bottom, shows client and server state.

On phones (Android), the same panels appear on three tabs: **Connect**, **Send** and **Inspect**.

## Connecting as a Client

1. In **Client Configuration**, choose a **Protocol**: TCP, UDP, WebSocket or HTTP.
2. Enter the **Host**:
   - TCP or UDP: an IP address or hostname, such as `127.0.0.1`
   - WebSocket: a URL, such as `ws://127.0.0.1:8080` or `wss://example.com/socket`
   - HTTP: a URL, such as `http://127.0.0.1:8080/api`. If you leave out `http://`, it is added.
3. Enter the **Port** when the field is shown.
4. For HTTP, choose the **HTTP Method** (GET, POST, PUT, DELETE, PATCH, HEAD or OPTIONS). Optionally tick **Enable Long-Polling** to keep receiving responses automatically.
5. Click **Connect**, or press **Ctrl+K**.

## Running a Server

1. In **Server Configuration**, choose **TCP Server**, **UDP Server**, **WebSocket Server** or **HTTP Server**.
2. Choose a **Bind Address**:
   - **Loopback Only (127.0.0.1)**: only this computer can connect.
   - **All Interfaces (0.0.0.0)**: other devices on your network can connect.
   - A specific network interface.
3. Enter a **Port** and click **Start Server**, or press **Ctrl+R**.

Connected clients appear in **Connected Clients**.

The built-in HTTP server is a simple local mock server. It accepts requests that have a `Content-Length` header and rejects chunked transfer encoding.

## Sending Messages

1. In **Message Composition**, choose a **Format**: JSON, XML, CSV, Text, Binary or Hex.
2. Type the payload. You can also use **Load** (Ctrl+O) to read it from a file, and **Save** (Ctrl+S) to write it to one.
3. In **Server Configuration**, choose the **Send Mode**:
   - **Remote Server**: send through your client connection.
   - **Broadcast to All Clients**: send from your server to every connected client.
   - **Send to Selected Client**: send from your server to the client chosen in **Target Client**.
4. Click **Send Message**, or press **Ctrl+Return**.

### Formats

| Format | Example |
|---|---|
| JSON | `{"name": "Alice", "age": 30}` |
| XML | `<user><name>Alice</name></user>` |
| CSV | `name,age` on one line, `Alice,30` on the next |
| Text | Any plain text |
| Hex | `48 65 6c 6c 6f` (sends the bytes for "Hello") |
| Binary | Raw bytes |

## Workspaces

A workspace saves your complete setup: connection settings, payload, variables, TCP framing, HTTP method and polling preference. It also keeps the conversation captured while it was active.

- **Save**: enter a name and click **Save**.
- **Open**: pick a name and click **Open**.

The last active workspace and its conversation are restored the next time CommLink starts.

Authentication fields are never saved; you re-enter them each session. Headers and variables are saved exactly as typed, so don't put passwords or tokens there unless you mean to save them.

### Options

Click **Options** to configure the workspace. Disconnect first if you want to change transport settings.

| Tab | Settings |
|---|---|
| **TCP** | Framing: raw stream chunks, newline, custom delimiter (hex) or 32-bit length prefix. TCP keep-alive. Both peers must use the same framing. |
| **HTTP** | Extra headers, timeout, and authentication: None, Bearer token or Basic |
| **WebSocket** | Ping interval |
| **Variables / History** | Variables and history retention (see below) |

### Variables

Enter one variable per line in the form `NAME=value`, for example `HOST=127.0.0.1`. Then write `${HOST}` anywhere in an address, header or payload. Variables are expanded once, and CommLink tells you if one is missing.

### History retention

**Delete history older than** removes old history records when CommLink starts. Set it to 0 to keep everything.

## Inspecting Traffic

The **Traffic** tab lists every captured message. Type in the filter box to match direction, protocol, endpoint or content, then select a row to see:

- **Text**: the message as text
- **Hex**: the exact bytes
- **Decoded**: the parsed content
- **Wire / Details**: endpoints, UTC timestamp, and for HTTP, the status, headers and timing

**Use Payload** copies a message into the composer without sending it. **Export Conversation** saves the whole conversation to JSON, with payloads stored safely as Base64.

Traffic keeps up to 2,000 messages or 64 MiB, whichever comes first. HTTP and WebSocket captures show application data, not the underlying TLS or protocol framing.

## Replay

**Replay** sends the current payload repeatedly to the destination selected in **Send Mode**.

1. Set the **count** and the **interval** between sends.
2. Optionally add an **assertion** that each response must pass:
   - **Response contains text**
   - **Exact response bytes (hex)**
   - **JSON field equals**: the path uses dots, with numbers for array positions, for example `data.items.0.id`
3. Start the replay. The status line shows progress and results, and **Stop** cancels any remaining sends.

Each assertion checks the first response that arrives after each send. For HTTP, responses are matched to the replay request, so background polling can't satisfy an assertion by accident.

## TCP Invite: Connecting Two CommLink Apps Across Networks

TCP Invite lets two CommLink apps talk over TCP even when neither can accept incoming connections, for example a phone on mobile data and a laptop on Wi-Fi. Both apps connect out to a relay server, which pairs them using a one-time code.

**Local test, both apps on one computer:**

1. Start the relay (requires Python 3.9+):
   ```sh
   python3 scripts/tcp-relay.py
   ```
2. Open two CommLink windows and choose **TCP** in Client Configuration on both.
3. In the first window, click **TCP Invite…**, enter `tcp://127.0.0.1:8765`, and click **Create invite**. Click **Copy code**.
4. In the second window, click **TCP Invite…**, enter the same relay address, paste the code, and click **Join**.
5. Send messages from either window.

**Across the internet**, run the relay on a public server with a TLS certificate:

```sh
python3 scripts/tcp-relay.py --host 0.0.0.0 --port 8765 \
  --cert /path/to/fullchain.pem --key /path/to/privkey.pem
```

Both apps then use `tls://your-relay-hostname:8765`.

- Codes expire after five minutes and can be used only once.
- Disconnecting either app ends the session.
- The relay operator can read forwarded messages, so only use a relay you trust.

## History

The **History** tab holds every message from past sessions, stored on your computer. Use **Search** and the **Direction**, **From** and **To** filters to find messages. Selecting a message shows its details, and **Use Payload** copies it into the composer.

**📤 Export** saves the filtered results. **🗑️ Clear History** deletes all records.

## Clearing and Exporting

- **Clear Messages** (Ctrl+L) clears the message tabs and Traffic; History is kept.
- **Export Messages** (Ctrl+E) saves the messages shown to JSON, CSV or text.
- **Export Logs** (Ctrl+Shift+E) saves the Logs tab.

## Appearance

Choose **View → Appearance → Light Mode**, **Dark Mode** or **System Default**.

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| Ctrl+Return | Send message |
| Ctrl+K | Connect or disconnect |
| Ctrl+R | Start or stop the server |
| Ctrl+O | Load payload from a file |
| Ctrl+S | Save payload to a file |
| Ctrl+L | Clear messages |
| Ctrl+E | Export messages |
| Ctrl+Shift+E | Export logs |
| F1 | Show all keyboard shortcuts |

See the [Keyboard Shortcuts Reference](Keyboard_Shortcuts_Reference.md) for navigation and accessibility tips.

## Common Workflows

### Chat between two CommLink windows on one computer
1. **Window 1**: TCP Server, Bind Address Loopback Only, port 5000, then **Start Server**.
2. **Window 2**: Client Configuration, TCP, host `127.0.0.1`, port 5000, then **Connect**.
3. Window 2 sends with Send Mode **Remote Server**. Window 1 replies with **Broadcast to All Clients**.
4. Check **Server Received** in window 1 and **Client Received** in window 2.

### Test a REST API
1. Client Configuration: HTTP, host `https://api.github.com/zen`, method GET, then **Connect**.
2. Click **Send Message**.
3. Open **Traffic**, select the response, and check **Wire / Details** for its status, headers and timing.

### Load-test an endpoint and check the responses
1. Connect to the service and compose the request.
2. Open **Replay**, set count 50 and interval 200 ms, and add the assertion **Response contains text** `"ok"`.
3. Start it and watch the replay status for failures.

## Troubleshooting

| Problem | What to check |
|---|---|
| Can't connect | Host and port are correct, the server is running, and the **Logs** tab shows no errors |
| Server won't start | The port is already in use (choose another), or ports below 1024 need extra privileges |
| Other devices can't reach your server | Bind Address must be **All Interfaces** or your network interface, and the firewall must allow the port |
| TCP messages split or merged | Both sides must use the same **Framing** in Options → TCP |
| HTTPS or WSS error | The server's certificate must be valid and trusted by your system |
| TCP Invite fails | Both apps use the same relay address, the code hasn't expired, and you use `tls://` for any relay that isn't on your own computer |
| On Linux, `symbol lookup error ... /snap/core20/...` at startup | You launched from a terminal inside VS Code installed as a snap. Start CommLink from a normal terminal instead. |
