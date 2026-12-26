# MCP control

A local Model Context Protocol (MCP) client can inspect and edit the open Compositor window through `CompositorMcp.exe`, a small console program installed next to `Compositor.exe`. The client starts it over stdio. Edits go through the same commands, undo history and project format as the interface.

## Connect a client

1. Start Compositor.
2. Choose **Help > MCP Control**, then **Copy configuration**. It is a JSON server entry holding the full path of `CompositorMcp.exe` on this PC.
3. Paste it into your MCP client's server configuration. Each client documents where that is.

MCP control starts off. The first request that reaches the editor asks **Allow MCP control?** and remembers the answer for your Windows account. **Help > MCP Control** shows the choice, whether Compositor is listening, and the time of the last request. Clear **Allow MCP control** to block new requests at once, including from clients that are still running. To disconnect a client, remove the server from its configuration.

## Trust boundary

- The companion makes no network connection. It talks to Compositor through a Windows named pipe that only your Windows account can open. There is no listening port.
- Every request has a UUID, a deadline of at most five minutes and a size of at most 256 KB. Malformed, oversized, expired and repeated requests are refused.
- Requests run one at a time on the editor's UI thread. A request is refused while another is running, while a dialog or another tool is active, or while the project is busy.
- Every project-level request names a `project_id`. If you switch tabs, a stale ID is refused without touching the other document.
- `save_project_copy` and `export_png` take a new absolute path on a local drive, ending in `.comp` or `.png`. They refuse an existing path, a network path, a `..` segment and a folder behind a link or junction.
- Only one Compositor window listens at a time. A second one shows "Not listening" in **MCP Control**.
- `run_command` can start any command that is enabled in the editor, including ones that open files, close a project or change the document, so allowing MCP control is not limited to the other tools. The path checks above apply only to `save_project_copy` and `export_png`.
- Use only clients you trust with your projects: they can edit, save and export any open project.

## Tools

`list_projects`, `new_project`, `open_project`, `select_project`, `get_project`, `list_commands`, `run_command`, `preview`, `save_project`, `save_project_copy`, `export_png`, `add_layer`, `select_layer`, `edit_layer`, `duplicate_layer`, `move_layer`, `delete_layer`, `undo`, `redo`. The server publishes their schemas through `tools/list`.

1. Call `list_projects`, then `select_project` if the intended tab is not active. `get_project` returns the canvas size, the layer IDs from bottom to top and the supported blend modes.
2. `edit_layer` changes name, visibility, opacity, blend mode and placement in one undo step. Placement uses canvas pixels with a top-left origin; rotation is clockwise degrees.
3. `run_command` starts an enabled command from `list_commands` and returns at once. A command that opens a dialog leaves the dialog in the app.
4. `preview` returns a PNG up to 960 pixels on its longer side. It renders the whole canvas first, so it is slow and can be unavailable on very large canvases. `export_png` and `save_project_copy` also run on the editor's UI thread: the window does not respond until they finish, and a client that waits more than about a minute gives up while Compositor keeps working, so check the result before retrying.
5. `save_project` writes a project that already has a file. For an untitled project, use `save_project_copy` and then `open_project` on the copy. `delete_layer` refuses a layer that other layers use as a clipping source; use `run_command` for that case.

Importing media, text, shapes, painting, masks, selections and GIF frames have no dedicated tool. Many are reachable through `run_command`.
