# Triage Labels

The skills speak in terms of five canonical triage roles. This file maps those roles to the actual label strings used in this repo's issue tracker.

| Label in mattpocock/skills | Label in our tracker | Meaning                                  |
| -------------------------- | -------------------- | ---------------------------------------- |
| `needs-triage`             | `needs-triage`       | Maintainer needs to evaluate this issue  |
| `needs-info`               | `needs-info`         | Waiting on reporter for more information |
| `ready-for-agent`          | `ready-for-agent`    | Fully specified, ready for an AFK agent: triage (within the limits below), the operator, or the `coordinate-epic` coordinator on an approved epic |
| `ready-for-human`          | `ready-for-human`    | Requires human implementation            |
| `wontfix`                  | `wontfix`            | Will not be actioned                     |

When a skill mentions a role (e.g. "apply the AFK-ready triage label"), use the corresponding label string from this table.

`duplicate` is this repo's addition: another issue already covers this one.

The triage task in the software factory (`docs/factory.md`) applies exactly one
of `needs-info`, `ready-for-human`, `wontfix`, `duplicate` or `ready-for-agent`,
checked in `tools/factory.py`. It grants `ready-for-agent`, which starts the
cloud implementer, only to a ticket filed by someone with write access, with
acceptance criteria (`- [ ]`), that needs neither firmware nor hardware and is
not labelled `built-locally`; anything else it would have sent becomes
`ready-for-human`.
Triage skips a new issue labelled `built-locally`, as it skips an epic's
sub-issue, and the cloud implementer refuses one; to hand it to the factory,
remove `built-locally`, then add `triage`.
