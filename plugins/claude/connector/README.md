# Claude in DarkRadiant

Claude can look at the map that is open in DarkRadiant and change it: find and read lights and other
entities, add, move, change and delete them, undo, save, and take pictures from any place in the map.

It has two halves:

- `claude.dll` in DarkRadiant's `plugins` folder (`plugins/claude/*.cpp`). It listens on this computer only,
  on a new port with a new password at every start, both kept in the user's own settings folder.
  Switch it off in Edit > Preferences > Settings > Claude.
- This folder: the MCP server that Claude starts. It needs Node.js, and no packages.

## Install

One of these is enough:

- **Claude desktop app:** double-click `darkradiant.mcpb` and press Install.
- **Claude plugin:** this folder is one. Upload it to your account, or `claude --plugin-dir <this folder>`.
- **Claude Code:** `claude mcp add darkradiant -- node <this folder>/server.js`

Then open a map in DarkRadiant and ask Claude about it.

`darkradiant.mcpb` is this folder as a zip file:

    zip -r darkradiant.mcpb manifest.json server.js README.md

## Without Claude's app

    node server.js call get_map_info
    node server.js call take_picture request.json --out picture.png

`request.json` holds the arguments, for example `{"entity": "light_12"}`.

## Good to know

- Every change is one step in DarkRadiant's own undo.
- Entities with brushes of their own are not moved, renamed or deleted unless that is asked for expressly. It would
  make the compiled files of a finished level out of date, and its monsters would stop finding their way.
- Before Claude's first save of a map, a copy of the old file goes to `claude_backups` in the settings folder.
- The pictures show direct light only. The game adds more, so judge the final look there.
