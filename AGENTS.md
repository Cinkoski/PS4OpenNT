# Agent instructions

## Commits

- Write commit subjects in English as `[COMPONENT, UPPERCASE] short name`.
- Keep the subject imperative, concise, and at most 72 characters after the prefix.
- Add a blank line and one to three short English sentences describing why and
  what changed.
- Use one logical driver or component change per commit. Give each major
  migration its own commit.
- Do not mix source migration, unrelated cleanup, generated exports, or
  independent LiberNT fixes in one commit.
- Run the narrowest relevant validation and mention skipped or unavailable
  validation in the commit description.
- Include `Co-authored-by: Copilot App
  <223556219+Copilot@users.noreply.github.com>` unless the user explicitly asks
  not to include it.
- Do not commit without an explicit user request.
- Never amend, squash, rebase, force-push, stash, reset, or rewrite shared
  history unless the user explicitly requests it.

Examples:

```text
[PS4GPU] own submit queue policy

Keep ring pressure and busy handling inside the PS4 display miniport.
```

```text
[LIBERNT] minimize PS4 integration patch

Retain only registered capabilities and unavoidable platform changes.
```
