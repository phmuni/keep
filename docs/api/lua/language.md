<!-- Written by tools/generate_api_docs.py from templates/common/lua/types/engine.lua: edit the comments there, not this file. -->

# language

The game's texts in other languages: a file each in assets/languages/, such as pt-BR.json, with `name` (what the player reads), `texts` ({ "Resume": "Continuar" }) and optionally `fonts` (for letters the game's own lack). The texts of the UI's documents, and what data models and `ui.text` put in them, are looked up by themselves, and change on the spot. The language is what the player chose (`settings.set("language", "pt-BR")`, kept in the save data), else the system's when the game has it, else the default one. A text without a translation is shown as it is.

### `language.list()`

The languages the game has, by id.

Returns `{ id: string, name: string }[]`.

### `language.current()`

The id of the one in use; "" while the texts are shown as they were written.

Returns `string`.

### `language.set(id)`

Uses another one until the game ends, or setFolder or setDefault is called (`settings.set("language", id)` is the player's choice, which is kept). "" shows the texts as they were written. False when there is no such language.

| Argument | Type | |
| --- | --- | --- |
| `id` | `string` |  |

Returns `boolean`.

### `language.text(text, values)`

A text in the player's language, with each {name} in it replaced: `language.text("{count} souls lost", { count = 120 })`.

| Argument | Type | |
| --- | --- | --- |
| `text` | `string` |  |
| `values` | `table<string, any>` (optional) | Each goes through tostring |

Returns `string`.

### `language.setFolder(folder)`

Where the languages are, relative to assets/ (project.json's "languages", or "languages"). The player's is chosen again among them.

| Argument | Type | |
| --- | --- | --- |
| `folder` | `string` |  |

### `language.folder()`

Returns `string`.

### `language.setDefault(id)`

The one for a player whose own the game does not have, and for texts another lacks (project.json's "language").

| Argument | Type | |
| --- | --- | --- |
| `id` | `string` |  |

### `language.defaultLanguage()`

Returns `string`.
