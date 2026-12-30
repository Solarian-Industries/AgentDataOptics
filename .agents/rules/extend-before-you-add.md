---
trigger: always_on
description: Extend an existing AgentDataOptics lens before adding a new one, measure each fault in one shared function, and name faults by physical cause
---

# Extend an Existing Lens Before Adding a New One

1. **Look first.** Before writing a lens, search the lens catalog (`AgentSkills/agent-data-optics/SKILL.md`) and `Source/AgentDataOpticsCore` for the physical fault you want to measure. Name the closest existing lens in your plan.
2. **Extend when the inputs match.** If a lens already looks at the same objects in the same way, add an option or a result field to it. A new body part, garment, pose, or clip is never a reason for a new lens.
3. **Add only for a different kind of input or sampling.** State in the pull request which lens you considered and why it could not be extended.
4. **One fault, one measurement.** Put a measurement that two lenses need in one shared function (`ADO_OpticsShared`), and call it from both with the same default limits.
5. **Name the cause, report the place.** Name a failure code after the physical cause (cloth inside the body, cloth floating, cloth folded), not the body part. Report the place as the nearest bone and position. Codes for faults that only exist at one part, such as a head-to-body seam mismatch, may name it.
6. **Replace outright.** When a shared check replaces an old one, remove the old call and failure code in the same change, and update every copy of the skill that the native MCP serves (`Skills/SKILL.md` and its mirrors). The PhysicsDirector re-vendor updates its callers, scripts, tests, and skills together.

Existing lenses do not all follow this yet. Do not copy their older checks; move them to a shared function when you change them.
