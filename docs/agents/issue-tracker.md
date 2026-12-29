# Issue tracker on GitLab

WiredGram issues and specs live in [8888moe/wiredgram](https://gitlab.com/8888moe/wiredgram/-/issues).
Use the authenticated GitLab API or `glab` against this project. The
`github` remote is a backup. Keep upstream Telegram and the dependency
mirrors out of project issue operations.

## Working with issues

Before writing, verify that `git remote get-url origin` points to
`gitlab.com:8888moe/wiredgram`. Use the project-local issue number
(`iid`) in URLs and references. Imported descriptions start with
`Imported from` and the original GitHub URL. Check that URL when resolving
a pre-migration reference.

For the REST API, use the project prefix
`/api/v4/projects/8888moe%2Fwiredgram`. Follow pagination on lists.

- Fetch a ticket with `GET /issues/:iid` and read its discussion with
  `GET /issues/:iid/notes`.
- List open issues with `GET /issues?state=opened`. Filter by `labels`
  using the names in [triage-labels.md](triage-labels.md).
- Publish a spec or ticket with `POST /issues` using `title`, `description`
  and `labels`.
- Comment with `POST /issues/:iid/notes` using `body`.
- Update labels with `PUT /issues/:iid` using `add_labels` or
  `remove_labels` to preserve unrelated labels.
- To close, post the explanation first, then update the issue with
  `state_event=close`.

Merge requests are outside the triage queue.

## Dependencies and wayfinding

Keep the parent spec or map linked in each child as `Part of #<iid>`
and list children in order in the parent description. Preserve existing
Parent sections on imported tickets. Use GitLab blocking links where
available, otherwise record `Blocked by: #<iid>, #<iid>` in the description.
Check the state of each blocker before starting work.

A wayfinding map carries the `wayfinder:map` label and sections for notes,
decisions and open questions. Each child carries its `wayfinder:<type>`
label (research, prototype, grilling or task). Select the first open,
unassigned child in map order whose blockers are closed. Claim it by
assigning yourself. On resolution, comment and close the child, then add
the decision and a link to the map.
