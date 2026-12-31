# Token diet
Every request re-reads the whole context. Keep it small.

- Keep replies short.
- Grep first, then read only the lines needed: at most 150 lines per read, 200 per command output.
- Send build and test output to a file; show only failures and the summary.
- Don't re-read files or docs already in context. Read only the relevant section of docs/ and HANDOFF.md.
- Look at screenshots only when a visual check is needed, cropped to the area.
- Combine related commands into one call.
- Wait for background jobs to notify you; never poll.
- Suggest `/compact` between tasks, and at a safe midpoint in a big one.
- No subagents unless asked; then at most 2 at once, with a cheaper model for read-only work.
