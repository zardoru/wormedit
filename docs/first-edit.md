# Your first chart edit

You need [VS Code](https://code.visualstudio.com/) and a C++ compiler. No Git.

| System | Compiler |
| --- | --- |
| Windows | [Visual Studio Build Tools](https://visualstudio.microsoft.com/visual-cpp-build-tools/). Tick **Desktop development with C++** in the installer. |
| macOS | Run `xcode-select --install` in Terminal. |
| Linux | GCC 14 or newer. On Ubuntu or Debian: `sudo apt install g++-14 make` |

1. On [the project page](https://github.com/zardoru/wormedit), choose **Code → Download ZIP** and extract it.
2. In VS Code, choose **File → Open Folder** and pick the folder that directly contains `README.md`.
   Windows often puts it inside another folder with the same name.
3. Press **Ctrl+Shift+B** (**Cmd+Shift+B** on a Mac). Choose **Trust Folder & Continue** when asked.

After a few seconds the last line should say that all checks passed. You're ready.

Open [notes.cpp](../src/edits/notes.cpp) for note behavior or
[move_notes.cpp](../src/edits/move_notes.cpp) for the Transform menu. Press the
same keys after each edit. If something is wrong, the end of the message says
whether it's your setup or your change, and where to look.

To see a value while you work, print it. Remove the line when you're done.

```cpp
printf("key %d of %d\n", key, count);
```

If you get lost, copy the original file out of the ZIP again.

## Try a bug fix

In `rotate_left`, change `return count - 1;` to `return count;` and rerun
the check. You should see this message.

```text
With 4 keys, Rotate lanes left moves key 0 to 4. Use a key from 0 to 3.
```

Counting starts at zero, so four keys end at 3. Put
the subtraction back and rerun. For a real bug, keep the failing example in
[edit_rules_tests.cpp](../tests/core/edit_rules_tests.cpp) to prevent a repeat.

## Add a Transform button

In [move_notes.cpp](../src/edits/move_notes.cpp), put this function above
`lane_moves()`. Keys start at zero. The editor handles each side separately
and skips scratch and pedal lanes.

```cpp
int swap_outside_keys(int key, int count) {
    if (key == 0) return count - 1;
    if (key == count - 1) return 0;
    return key;
}
```

In the same file, add this row under the two rotations.

```cpp
{"swap-outside", "Swap outside keys", swap_outside_keys},
```

Save and run the check. Look for `Swap outside keys` with `ABCD -> DBCA` under it.
If the name is missing, check that you saved the file and added the menu row.
The check tries 1 through 48 keys. To test the exact order too, add this line
in [check_examples](../tests/core/edit_rules_tests.cpp).

```cpp
expect_move("swap-outside", "ABCD", "DBCA");
```

Each letter is a note. Use a dot for an empty key, like `"A.."`.
[Try it in the editor](#try-it-in-the-editor). On the **Compose** tab, click an empty spot among the notes and press
Ctrl+A to select them. In the **Inspector** on the right, fold **Quantize / Snap** and open **Transform** below it.
On four keys your button should swap the outside pair while the middle pair stays put.
Ctrl+Z should restore the whole selection in one step.

## Change a note

In [notes.cpp](../src/edits/notes.cpp), `paint_over_note` decides what happens
when the brush reaches a note. `held_note_kind` decides what gets created
when you extend a note. To see the actual assignments to `note.kind` and
`note.end`, find `apply_to`. The test called `check_resize` edits a real note,
checks that its label survives, then shortens it back to a tap.

## Try it in the editor

This step needs CMake 3.25 or newer.

On Windows, [download CMake](https://cmake.org/download/), let its installer add it to the PATH, then
restart VS Code. macOS needs [CMake and Python 3](building/macos.md).

On Ubuntu 24.04, Debian 13 or newer, this installs the rest:

```sh
sudo apt install cmake python3 pkg-config zlib1g-dev libasound2-dev libpulse-dev libdbus-1-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev \
    libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev libdrm-dev libgbm-dev libudev-dev
```

Press **F1**, type **Run Task**, press Enter and pick **Build and run wormedit**.
The first build downloads and compiles everything. Expect 10 minutes on a fast computer and
much longer on a laptop. After that, a change in `src/edits/` takes well under a minute. Anything you print shows up in the VS Code terminal.

## Send it in

You need a free GitHub account, but still no Git.

1. Open the file you changed on GitHub, for example
   [move_notes.cpp](https://github.com/zardoru/wormedit/blob/main/src/edits/move_notes.cpp).
2. Choose the pencil (**Edit this file**). GitHub offers to fork the project, which makes your own copy. Accept.
3. Replace the text with yours, then choose **Commit changes** and **Propose changes**.
4. Choose **Create pull request** and say what you changed and why. One sentence is fine.

If you changed a second file, open it in your fork, on the branch GitHub just made, and edit it the same way.
Automatic checks run on the pull request. A red mark there doesn't break anything for anyone.
Ask in the pull request if you can't tell what it wants.

## Work on a lane

For a playable column, open [lane_profiles.cpp](../src/core/lane_profiles.cpp)
and find `make_bms_double_scratch_profile`. Its last row adds the second scratch.

```cpp
{.id_offset = 9, .name = "Scratch 2", .role = lane_role_t::scratch, .visible_channel = "26"},
```

Row order sets the display order. Keep existing IDs stable and give a new
row an unused offset. On this first stage, offset 9 becomes ID 109. Use the
channel specified by the format. The builder fills in the related channels.
Check the number-row bindings too. This profile has ten available keys.

Start with `double scratch keeps both scratch IDs and channels` in
[lane_profile_tests.cpp](../tests/core/lane_profile_tests.cpp). The channel
map test in the same file checks the complete order. Preserve existing file
mappings when adding a layout variant. A new interactive strip such as the
measure lane also needs drawing and pointer handling. Follow the
[canvas lane checklist](architecture.md#adding-a-selectable-canvas-lane).

## Run the focused tests

For a fresh checkout, install the [build prerequisites](building.md) and run
`cmake --preset headless` once. Then run these commands after each change.

```sh
cmake --build build/headless --target wormedit_core_tests --parallel 4
build/headless/tests/wormedit_core_tests '[lane-transform],[selection-transform],[lane-profile]'
```

With a test-enabled app build, substitute `build` for `build/headless` in
both commands. For changes outside `src/edits/`, run `scripts/gate.sh` there before
submitting to check the full application, including the actual button routes.
