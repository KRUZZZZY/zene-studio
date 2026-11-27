FALSE-POSITIVE

# new-p23-71: CrossoverEQ "mute" buttons

The finding reads the model value as "muted". The model is the band-on flag, and the button is deliberately inverted in the GUI. No product change is needed.

## Evidence (file:line)
- `plugins/CrossoverEQ/CrossoverEQControlDialog.cpp:102`: each button gets `setObjectName("btn-mute-inv")`. This is the inverted mute style.
- `data/themes/default/style.css:481-483` and `data/themes/classic/style.css:427-429`: `QPushButton#btn-mute-inv:checked` shows `speaker.svg`, the normal audible speaker.
- `data/themes/default/style.css:517-521` and `data/themes/classic/style.css:463-467`: `QPushButton#btn-mute-inv` (unchecked) shows `speaker_slash.svg` with the red muted background.
- So on defaults (model true, button checked) the UI shows an audible speaker and the band plays. Unchecking shows the red slashed speaker and silences the band. That is the correct behaviour for the button, not an enable/mute swap.
- `plugins/CrossoverEQ/CrossoverEQ.cpp:95-109` (`addBand`, parameter `enabled`) and `:153-177`: the model value feeds `enabled` and the band is summed when it is true. The filter still runs when it is off. Name and tooltip say "mute" but the model means "on".
- `plugins/CrossoverEQ/CrossoverEQControls.cpp:44-47`: defaults are `true`, so all bands are on by default, as intended.
- `tests/reference/CrossoverEQ/CrossoverEQ.cpp:149-179` (`if( mute1 )` ...) and `tests/reference/CrossoverEQ/CrossoverEQControlDialog.cpp:102`: the upstream LMMS reference has the same polarity (`true` = band on, `btn-mute-inv`).
- `tests/src/plugins/CrossoverEQMuteHistoryTest.cpp:29-30,152-157`: the existing test states the contract that the "Mute Band N" model is false when the band is silenced.
- The proposed fix ("default false, gate with `if (!muteX)`") would invert the saved-data meaning. Existing projects store `mute1..4` with `true` = band on, so every saved project would flip. It would also fight the inverted button style. That is collateral damage under rule 4, so I did not do it.

## Commands
- No build or test was run. The verdict rests on code reading only, and I did not look at the button in a running GUI. The polarity is established by the CSS selectors above.
- `git status` was clean at start (HEAD 23cd3568d9).

## Other findings
- The user-facing label and tooltip say "Mute band N", but the model is "band on". The saved attribute names (`mute1..4`) are an existing project-format contract and are not renamed here.

Delegation: none. This was a read-only verdict on a handful of lines, which was smaller than writing a request, and no build or test run was needed.
