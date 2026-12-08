Red Alert 2 Access 0.4 -screen reader support for the CnCNet Yuri's Revenge client and the game

Speaks through NVDA. If NVDA is not running it uses the Windows voice.
Start the game the normal way: the "Yuri's Revenge CnCNet" shortcut on the desktop.

MOVING AROUND A SCREEN
Tab, Shift+Tab        next or previous control
Up, Down              next or previous control. In a list or combo box: change the item
Left, Right           change a combo box, slider or tab page
Page Up, Page Down    jump 10 items in a list or combo box
Home, End             first or last item in a list or combo box; first or last control elsewhere
Letters and numbers   in a list or combo box: next item starting with that letter.
                      Elsewhere: next control starting with that letter
Ctrl+Tab              switch tab pages (for example in Options)

DOING THINGS
Enter                 press a button, tick a check box. In a list: open or join the item
                      (same as a double click)
Space                 press a button, tick a check box. In a list: single click
Escape                press the screen's Cancel, Back, Close or Main Menu button
Applications key      right-click menu for the control (also Shift+F10).
                      In the menu: Up, Down, Enter, Escape

EDIT BOXES (chat, map search, names, passwords)
Type normally. Each letter is spoken; Left and Right speak the letter at the cursor.
Up or Down reads the whole text. Enter sends it. Tab leaves the box.

READING
F5                    read all the text on the screen (map name, game mode, messages)
F6                    where am I: screen name, focused control, position
F7                    last three chat messages
F8                    automatic chat reading on or off (on at start)
F9                    description of the focused control (its tooltip)

THE CLIENT'S OWN KEYS
F1 top bar, F2 main menu, F3 CnCNet lobby, F4 private messages, F12 options.

IN THE GAME (missions and skirmish)
The mod speaks the game's messages (objectives, "Mission Saved") and what you select.
Keys as in DoW Access:
Ctrl+Page Down, Ctrl+Page Up   category: Units (yours), Buildings (yours), Enemies,
                               Allies, Neutral (civilians, tech buildings, targets),
                               Resources (ore and gem fields), Landmarks (bridges)
Shift+Page Down, Shift+Page Up subcategory: one kind of unit or building
Page Down, Page Up             next or previous result, nearest first. Says name, health
                               if hurt, veterancy, distance and direction ("12 north east")
Ctrl+arrows                    map cursor: 4 cells that way (Ctrl+Shift+arrows: 1 cell).
                               Says what is there: units, buildings, road, water, bridge,
                               "unexplored". The cursor's place is the pick, like a result
End                            camera to the pick
Home                           select the pick (Shift+Home adds it to the selection)
Enter                          menu for the pick: the selection's order on it (Move,
                               Attack, Occupy, Enter, Go in and repair...), Force attack,
                               Move there, Select it, Select all of this kind, Deploy it,
                               Camera to it. Up, Down, Enter, Escape
I                              information on the pick (health, owner, ammo, power)
Shift+I                        what is selected
O                              credits, power, and ore income a minute (after the
                               first 20 seconds)
Shift+O                        what is being built: each factory, its progress and
                               what waits in its queue
Ctrl+O                         harvesters (what each does, how full, where) and the
                               ore fields you know of with their worth in credits
Q, W, E, R                     the game's sidebar tabs (buildings, defenses, infantry,
                               vehicles), and the mod's build menu for that tab:
                               Up/Down items with cost, progress or how many queued,
                               Enter builds (again: one more in the queue; on hold:
                               resumes), Shift+Enter queues 5 units,
                               Backspace holds, then cancels (with a queue: takes one off),
                               Escape closes. I and O still work with the menu open.
                               A finished building: Enter starts placing it
                               A building says "busy with ..." while the construction
                               yard builds something else
Said by itself                 "Power Plant ready to place"; new units as they come out
                               ("2 GI ready"); a harvester that stops working
                               ("Chrono Miner idle, 12 north")
Placing                        Up/Down (or Page Up/Page Down) go through the free spots
                               near your buildings, Enter places, Escape cancels
Shift+Enter                    the game's own Enter
Distances start from your construction yard; without one, from the selection.

THE GAME'S MENU (Escape: Game Options, Game Controls, Sound, Keyboard, Save, Load, Abort)
Escape opens it, as in the game. The menu's title and the first control are spoken.
Up, Down, Tab, Shift+Tab      next or previous control (Home, End: first or last)
Letters                       next control starting with that letter
Enter, Space                  press a button, tick a check box. In a list: open the item
In a list                     Up, Down, Page Up, Page Down, Home, End choose the item
                              (saved games, newest first)
On a slider                   Left, Right change it; Page Up, Page Down bigger steps
In the save name              type the name; Up or Down leaves it; Insert reads it
Escape                        the menu's Back, Resume or Cancel button
F5                            read the whole menu; F6 where am I
Enemies are only listed while you can see them.
All the game's own keys still work (T, P, S, D, G, digits for teams and so on).

FILES
The game part is RA2AccessGame.dll in the game folder, with nvdaControllerClient.dll
(32-bit). The client adds it to the game's start; no game file is changed.
Its log is RA2AccessGame.log in the game folder.
The client part lives in the game's Resources folder:
RA2AccessBoot.dll, RA2Access\RA2Access.dll, 0Harmony.dll, nvdaControllerClient.dll,
and two lines in clientdx.exe.config (also clientogl and clientxna).
The log is Resources\RA2Access.log.
A CnCNet client update replaces the config files. The mod puts its lines back into the
downloaded copies as the client closes for the update, so speech should still work after one.
If it ever does not, run install.ps1 again.
To remove the mod run uninstall.ps1 (it puts the original config files back).
