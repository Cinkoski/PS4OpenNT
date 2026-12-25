@AGENTS.md

## Model selection

Use Sonnet 5.6 at medium effort by default. Use Opus 5.6 at medium effort only for:

- writing a plan;
- hard debugging;
- designing architecture;
- writing complicated code;
- a task that Sonnet 5.6 Medium has failed twice.

How to apply this:

- You cannot change the main session's model yourself, so delegate with the Agent
  tool. This section is the user's standing request to use these two subagents.
- On Sonnet, hand the work listed above to the `opus-expert` subagent and do
  everything else yourself.
- On Opus, do the work listed above yourself and hand everything else to the
  `sonnet-worker` subagent. Answer directly when no real work is needed.
- A failed attempt is one whose result does not meet the task or does not pass its
  validation. After the second failed attempt at the same task, stop retrying on
  Sonnet and give `opus-expert` the task, both attempts, and the exact errors.
- Once Opus finishes a plan or design, return to Sonnet for the routine parts.
