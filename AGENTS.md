# Agent instructions

## Language

- Write all code, including identifiers, comments, and messages, in English.
- Write all instructions, documentation, commit messages, and pull request
  titles and descriptions in English.
- This applies without exception, even when the user writes in another language.

## Testing

- Do not run the test suites locally by default. Push the branch, open a pull
  request, and read the results of the `Tests` workflow.
- Run a test locally only to debug a failure the workflow reported, or when the
  change cannot be pushed. Run only the failing or affected tests.
- The workflow does not cover the QEMU matrix or PS4 hardware. Say so when a
  change needs them.

## Commits

- Write commit subjects in English as `[COMPONENT, UPPERCASE] short name`.
- Keep the subject imperative, concise, and at most 72 characters after the prefix.
- Add a blank line and one to three short English sentences describing why and
  what changed.
- Use one logical driver or component change per commit. Give each major
  migration its own commit.
- Do not mix source migration, unrelated cleanup, generated exports, or
  independent LiberNT fixes in one commit.
- Mention skipped or unavailable validation in the commit description.
- Include a `Co-authored-by` trailer naming the agent that made the change,
  unless the user explicitly asks not to include it. Copilot uses
  `Co-authored-by: Copilot App <223556219+Copilot@users.noreply.github.com>`;
  Claude uses its own default attribution, never the Copilot trailer.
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
