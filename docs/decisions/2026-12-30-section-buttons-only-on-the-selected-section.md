# Section buttons only on the selected section

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-30

## Context

The buttons of a section (colour, duplicate, delete, favorite) showed on
hover, right behind name and tempo tag. The pointer that came to select the
section made them appear under itself: zoomed out (sections 125 to 245 px
wide) a click into the middle opened the colours or duplicated the section.
With a long name it could happen at any width. Clips had the same problem
([decision](2026-10-31-clip-leiste-nur-gewaehlt.md)).

## Decision

- **The buttons show only on the selected section** (and while one of them has
  the keyboard focus), no longer on hover — as for clips.
- **A click into the middle always selects.** A tempo tag that reaches over the
  middle of a narrow section leaves its clicks to the section until that one is
  selected; then it opens the tempo popover. In a wide section one click on the
  tag is enough, as before.
- Rejected: hiding the buttons on hover only below a fixed width — where they
  stand depends on the length of name and tempo tag.

## Consequences

- To use a button of a section: click the section first.
- The selected section keeps its buttons at every width; in a very narrow one
  they fill it. Enter opens its tempo popover, zooming in gives room.
- Test: `section_click_flow`.
