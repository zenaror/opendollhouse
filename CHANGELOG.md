# Changelog

Notable changes for players and contributors, following
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## Unreleased

### Portable controls and saves

- Android preserves profile and language choices when its launcher is
  recreated, verifies new profile backups, and rejects incomplete ZIP imports.
- Android touch can pan inside the lot and keep an item ready for another
  purchase. Switch, Vita and Android accept fresh touches after a release
  outside the game area.
- New 3DS can inspect queued actions before cancelling them and shares more
  inventory, career, catalog and household information with the PC.
- Profile transfers preserve current settings on portable hosts. Large audio
  archives and selective lot reads use 64-bit file offsets.
- Portable interfaces support more scripts, including wrapped Hebrew text
  with mixed directions and Thai marks and dictionary-based line breaks. Switch, Vita, and Android can scroll long help, catalog and
  dialog text with their native controls.
- New 3DS can change simulation speed without leaving Buy or Build Mode,
  page through large action menus, and inspect family biographies,
  relationships, inventory and fame details.
- Console text entry preserves complete lot titles and descriptions and
  long SimAntics responses. Downloads can include loose IFF objects, and
  more ports can import and select patch profiles.
- Windows remembers the selected language. Portable logs recover a bounded
  tail from the last completed checkpoint after a crash.
- Vita builds include the LiveArea icon, background, Start panel and launch image.
- Vita has an optional build setting for reusing temporary storage during
  autonomy searches and combining supported script checks. It defaults to off.

- New 3DS shows the original illustrations in SimAntics pop-ups and
  displays Unicode text in their titles, messages and buttons, and in
  Create a Family names and biographies.
- New 3DS shows the adult or child spellbook with the original recipe order,
  illustrations, and discoveries. The phonebook shows the selected Sim's
  portrait and supports names in Latin, Cyrillic, and Japanese script.
- New 3DS lets players page through complete item descriptions, ratings
  and skills in Buy and Build Mode.
- New 3DS previews clothing on the selected Sim and lets players choose by
  touch or directional buttons before confirming the outfit.
- New 3DS keeps doors, windows and fireplaces ready for another placement
  while the household can afford one. Visit exit prompts show their original
  illustrations, and Create a Sim starts with the same first adult as on PC.
- New 3DS uses the same original lighting for Sims and pets as the PC.
- New 3DS can rezone lots from the neighborhood, show roofs in Live Mode,
  and cancel every queued player action. The camera keeps its focus when
  rotating or zooming.
- New 3DS can page through long messages and reopen tutorial help from the
  touch screen. The House and Relationships panels show the PC's lot
  measurements, ratings and relationship badges.
- New 3DS shows school report cards, career skill requirements and the
  friendship and skill requirements for Superstar fame.
- New 3DS shows Build catalog prices and descriptions even when the family
  cannot afford the item. Free Will applies as shown in Options, and leaving
  an unchanged home goes straight to the quit confirmation.
- New 3DS can open and collapse tutorial help on the top screen and inspect
  the Live Mode details. Buy Mode displays catalog information when a
  household cannot afford an item.
- Portable Graphics Options expose sprite anti-aliasing. Switch, Vita and
  Android give touch players access to the relevant Build tool modifiers.
- Switch and Vita use the system keyboard for household, Sim and lot text
  fields, with separate accept and cancel results. New 3DS text prompts also
  preserve the typed UTF-8 response.
- Switch discards an interrupted controller gesture when the controller
  disconnects. Touch and mouse retain their own input state.
- Household saves check directly for existing family exports, including when
  an SD directory listing omits an accessible name. The game preserves
  conflicting exports and verifies their contents before writing.
- Vita uses NEON to check for unchanged canvas pixels. New 3DS packs groups
  of pixels when writing its two framebuffers. Both paths use the existing
  frame buffers and preserve the rendered pixels.

### Added

- Play Options can control background simulation on New 3DS and on Switch or
  Vita while the system leaves the game running behind an overlay.
- Android honors Background Simulation while the Activity remains running in
  the background and draws the updated lot when its surface returns.
- Play Options on PC, Android, Switch and Vita can export an offline HTML
  report when saving an occupied home. It includes household members and lot
  pictures under `Web Pages` in the active neighborhood.
- New 3DS offers Reset Tutorial in Play Options when the active neighborhood
  has an eligible tutorial save.

### Changed

- New 3DS fills missing family portraits from the saved Sim or pet appearance
  when that portrait is requested. Authored portraits are preserved.
- Switch and Vita refresh object and Sim hover feedback on the same schedule
  as the PC interface.
- Portable session reports preserve early errors and save and lot milestones
  when a long session fills the log. An incomplete session leaves a recovery
  report in the cache.
- The F1 portraits and queued Sim and pet actions reuse the same faces.
  Vita, Switch, New 3DS and Android can show a turning 3D head in the action
  menu using the Sim already loaded on the lot.
- Vita and Switch remember explicit graphics choices. New 3DS graphics
  controls now apply shadows, lighting, terrain detail and character detail
  to the active lot.
- Switch, Vita and Android show destination filters when choosing where to
  travel. Furniture in Buy Mode starts with the classic orientation and
  remembers the last placement direction on every target.

- Resource loading reuses bytes already read from the same IFF file. The
  neighborhood map also skips an extra pixel copy while house roofs animate.

- With Superstar installed, fans and celebrities are available before the
  first visit to Studio Town. Neighborhoods with the earlier, smaller
  population keep their existing Sims and receive the missing residents.

- Sand and snow on Vacation lots darken from dusk through dawn. The desktop
  Terrain Detail option also adjusts the detail drawn on these surfaces.
- Autumn ground in Magic Town responds to the day cycle and the desktop
  Terrain Detail setting.
- Dark grass in Magic Town follows its own day-cycle shading and supports
  the desktop Terrain Detail setting.
- On desktop, Build Mode remembers the selected tool and material when
  returning from the neighborhood or opening another lot. The roof
  catalog keeps its current page when reselected.
- Desktop Build Mode fits 10 items per catalog page at 800×600 and 20 at
  1024×768. Returning to Build opens the page of the selected material.
- The neighborhood music follows the selected game language. US English
  uses the US playlist and other languages use the international playlist.
- Quitting from a saved home asks for confirmation. Playing or making further
  changes brings back the prompt to save before quitting.
- Magic Town can import households from `.MTF` archives, including their
  home and Magic Coins. Saving an occupied Magic Town home writes this format.
- Replacing a household in Magic Town updates the displaced household's
  automatic export to a family-bin archive.
- Moving into Magic Town starts at 7:00. Returning to the map without
  saving restores both the household funds and its Magic Coins.
- Saving a new household preserves a previous household's export when
  its filename is already in use.
- An ordinary home purchase asks for a new confirmation if the lot price
  changes while the purchase dialog is open.
- Saving an occupied home also updates the resident household's family export,
  including the current lot and each Sim's inventory.
- Saving a visit reuses the lot pictures, reducing the wait before the
  game returns control or closes.

- Raising and lowering terrain uses the original height step and price. In
  desktop Build mode, Undo and Redo restore the terrain, lawn and household funds.
  Terrain updates while the button is held, and the whole stroke takes one Undo.
- Desktop Build mode can undo and redo roof pitch and style changes alongside
  earlier edits to the lot.
- Pets use the intended training amounts when learning skills such as pouncing.
- The PC action queue uses the same full-size Sim and pet portraits as the
  Live Mode panel, including when the save only contains a small thumbnail.
- After reopening a home, a queued action can interrupt a resumed animation
  as it does in the original game.
- Pausing Live mode captures the current pose of Sims on the displayed floor
  for the scene and the next save.
- Watching television resumes at the right point after reopening a save
  made while a Sim was sitting down.
- The desktop camera follows the original lot boundaries. Rotating when the
  view points beyond the playable lot brings the camera back over the terrain.
- The desktop lot shows its paused indicator when switching away from the
  game with background simulation disabled.
- Lot radios pause when switching away pauses the simulation. The desktop game
  waits for focus before starting new outdoor ambience sounds.
- Vacation Island rentals choose the first vacant shelter in the original
  game's search order.
- Changing a lot between residential and community clears its name and
  description in the active language and preserves the other translations.
- Sims round their positions as the original does when following a route,
  avoiding some unnecessary detours after walking through a door.
- Reopening a lot restores its saved camera angle. Sims that turn to face
  the camera use that angle from the moment the lot loads.
- Portable Play Options show Auto Snapshot and Live PIP as unavailable until
  those features are implemented.
- Scripts find people in the game's registration order, including after
  loading a saved lot. This affects who the Tragic Clown approaches.
- Neighborhood walk-by visits start on schedule even during busy simulation steps.
- Sims recalculate their approach after getting out of a chair, avoiding an
  extra turn before they start walking.
- Sims keep walking through doorways after loading an original save.
- Sims can retry a blocked doorway without an extra pause for each failed approach.
- Sims can wait for a busy cooking appliance before heating a meal.
- Sims finish their shift when the carpool drives away, including affected saves
  made while a Sim was still at work.
- Newspaper job offers show the icon for the advertised career.
- The desktop neighborhood card shows the address of an unnamed community lot once.
- Animations resumed from original PC saves use the clip's duration.
- Sims check whether a bed or seat is occupied before getting into position.
- A Sim blocked while getting out of bed can ask the other Sim to move aside.
- When a Sim blocks a walkway, the request to move aside can suggest a direction
  based on the route. The waiting Sim can turn toward the other Sim and resume
  walking when the passage clears. Saves retain the request and both Sims' actions.
- Sims can reach the public phone from inside the Studio Town venue when the route passes through several rooms.
- Radios and other lot sounds follow the original game's zoom, floor and stereo balance.
- Sims keep their final pose between idle animations, avoiding a visible flicker.
- Character animations draw at the last model update, keeping their pose
  consistent across display frames between simulation updates.
- Sims turn their heads toward objects as in the DVD game. Look targets
  are released when the object disappears or moves to another floor.
- Looking at a moving Sim uses their simulation position independently of frame rate.
- Sims turn before setting off when they stand up to walk in another direction.
- The phone contact list hides Sims from the caller's own household and
  lists neighbors according to the original game's household rules.
- The Studio Town travel map keeps its music through loading and fades into Live mode.
  Returning home keeps the lot audio instead of playing the startup music.
- The Vacation Island destination map plays its own soundtrack and beach sounds.
  The soundtrack continues through loading and fades into Live mode.
- Sounds from the family's current lot stop when an expansion destination map
  opens. A stopped radio or TV waits for a new playback request from the object.
- Magic Town visits use their own warning when leaving through the neighborhood
  button. Return through the lot to preserve changes from the visit.
- Magic Town visits use the trip's arrival time and keep the home clock paused
  until the family returns.
- Visitors only see and choose actions their lot and inventory permit. The
  public Magic Town janitor no longer shows blank dismissal options.
- Queued actions keep the selected menu wording, including product names and prices.
- Newly created Sims and pets retain their authored age and species when
  their saved profile lacks those fields.
- Vehicles looking for an open spot along the road now follow the original
  order and keep their intended facing.
- Studio Town visits begin at the time set by the trip, as in the original game.
- Sims look for an open spot in the original order when they enter near an
  object. In Studio Town, this lets the janitor arrive beside the public phone.
- Sims respond to daylight, room lighting and nearby lamps on both floors at
  medium and high Character Detail on PC. Seated Sims use room light too.
- A lamp being moved no longer lights its old spot while held in Buy or Build
  mode. The room updates again when the move is cancelled or confirmed.
- The PC Interface Effects option now controls fades between graphics, sound
  and gameplay settings pages.
- Newly arriving neighbors use the original initialization order, profile
  fields and starting needs. This also removes an online-game state change
  that does not belong in The Sims 1. Broader autonomy differences remain
  under comparison.
- Character Detail changes reach Sims outside the current view as well as
  visible Sims, preserving the original material-setting behavior. Full Sim
  lighting is still under comparison.
- Older behavior scripts retain their declared arguments and local variables.
  Saves from earlier debug builds can still load the affected actions.
- Sims stop repeating the same route when they make no progress around a
  blocking object. In the Novato household, this lets a visitor continue
  to the next destination.
- Restoring an incomplete neighborhood reports failed copies and preserves
  older backups.
- Reaching for objects uses the original height and animation-event rules,
  including child and seated animations and pickup/put callbacks. New native
  saves preserve the current step of these actions and require updated builds
  when shared between platforms.
- Fixed loading some saves from earlier experimental builds, preserving their
  object relationships and the loading order needed to continue playing.
- Sims can autonomously join activities already being used by another Sim,
  using the original eligibility checks and selection rules.
- Sims keep their walking animation and direction when passing through doors,
  following the original movement rules. New saves also retain the movement
  history needed to continue these actions. Compatibility with earlier
  experimental saves remains under validation.
- Objects run their original loading routines when a lot opens, including
  newly created expansion helpers. Helpers that do not belong on the current
  lot can leave normally instead of repeatedly failing.
- Animation events and held-object changes follow the original script rules
  more closely. New saves preserve the associated animation state and require
  updated builds when shared between platforms.
- Interaction positions use the original oriented search and weighted destination
  selection, including the chosen chair's entry action. Walking paths also use
  the original weighted regions, corner refinement and final-facing rules.
  Movement and animation timing differences remain under comparison.
- Walking and turning share a movement request that can survive saving and
  reopening a house. New saves require updated builds when transferred between
  platforms. Original-game save behavior is still under comparison.
- Roofs use the original game's piece shapes, texture coordinates and placement,
  including their response to terrain and upper floors. Character Detail follows
  the original material history when roofs change or house pictures are taken.
  Texture filtering remains under comparison.
- The dedicated roof view and the three wall views have separate selections.
  Floor controls respect the current mode, and applying a roof style shows it.
- Saving a changed house refreshes both sizes of its map pictures and their
  placement information. Picture capture uses daytime and high terrain detail,
  then restores the live view without advancing the simulation.
- Ordinary grass uses the original color tables, detail levels and wall-edge
  shading in all four camera directions. Other terrain and scene-lighting
  differences remain under review.
- Floors, walls and ordinary objects use the original room-lighting palette
  and day/night limits. Standard floors and walls also use the game's local
  lamp-light masks. Sim shading, terrain, roofs and special surfaces still
  need further work.
- Studio Town uses separate music for its map and public lot editor. Entering
  an editor no longer restarts the opening music, and switching between its
  Buy and Build modes keeps the current song playing.
- Autonomous action priorities use the original need calculations and order of
  operations, including small gains near the decision threshold. Checks that
  change an action's effects remain supported; other differences in autonomous
  behavior remain under review.
- Entering a residential house uses the game's gradual neighborhood fade.
  The fade continues after the lot appears and ends without starting a new score.
- Autonomous choices use the original lottery among the best eligible actions,
  with the group size affected by Logic. The selected game data supplies the
  tuning values. Other differences in autonomous behavior remain under review.
- Changing between Buy and Build keeps the current song playing until it
  finishes, as observed in the original Complete Collection.
- Music diagnostics record the requested event and each track that actually
  starts, helping identify unexpected songs during screen and mode changes.

### Fixed

- The classic control panel moves the white mode marker when switching between
  Live, Buy, Build and Options.
- Fixed a New Nintendo 3DS startup error in packages built with GCC 16.
- Sims choose a surface for automatically placed objects, including Superstar
  trophies, using the original surface scores and distance rules.
- Reopening a native home save with an object in a Sim's hand preserves the
  current animation's progress without repeating callbacks already completed.
- Classic and older native home saves can finish an interrupted object
  transfer when the saved action records the object already in the Sim's hand.

- The desktop Fame panel shows activity previews for the selected rank.

- Saving a lot preserves the chosen roof pitch when it is very close to
  the previous pitch.

- Desktop Save and Quit prompts size their panels and buttons from the
  localized text. The neighborhood Quit prompt uses OK and Cancel.

- The numeric keypad Enter key confirms desktop prompts such as saving
  before returning to the neighborhood.

- The loading music follows the saved Music volume from the start of playback.
- On filesystems that report file changes, Build Mode refreshes the names,
  prices and descriptions of archived floors and wallpapers on the next launch.
- Saving during a trip now commits the visit and its neighbourhood record
  together. An interrupted save can recover the previous visit without leaving
  an extra copy behind on each retry.
- Amélio can approach a Sim on the ground floor to deliver the Magic Starter
  Kit, following the original delivery script.
- In desktop public lot editors, previewing an object from Buy or Build or
  picking up an existing object brings back the save prompt, even after
  cancelling. Closing the window offers Yes, No and Cancel. The in-game
  editor buttons show lot details.

- Illustrated object popups use the installed object's authored picture and
  center it in the dialog at its original sprite scale.
- Desktop illustrated notices use the DVD's window proportions, complete
  titles and text flow around the picture. Notice size stays consistent across
  resolutions with room for the same artwork and text.
- The first Downtown, Studio Town and Help notices size their windows
  from the illustration and text. The Help question keeps its two answers
  below the full message.

- Older household saves reconnect residents to their neighborhood records.
  Desktop Relationships excludes the selected Sim, uses full portrait cells,
  and shows the original filters and friendship and romance icons. When a
  character has no relationship portrait, the game renders one from the
  installed appearance with a background based on the lifetime score.
  Generated human portraits use the closer, eye-level framing of the DVD.

- Lots converted to community use open with their public phone when the
  expansion is installed. Converting back to residential clears it from the
  lot.
- In desktop Build Mode, floor tiles with the same name and price follow the
  original catalog order. Undo, Redo and the page arrows use the installed
  language for their tooltips.
- Placement checks every piece of an object. Buy and Build show the pool
  placement requirement when it applies, and rejected moves leave all
  pieces in place.
- Corrected the placement of pond water at all three zoom levels.
- Pond banks use the original coverage and follow the desktop sprite
  antialiasing preference.
- With desktop sprite antialiasing off, object edges draw as solid pixels
  without blending into the scenery behind them.
- Ponds draw the shoreline shapes stored in the lot. Build Mode previews
  connect new pond tiles before the edit is applied.
- Walls in front of a pond draw over its bank.

- Desktop construction tools respond on the first press after returning to
  the lot. Applying wallpaper charges the material price, and removing it
  refunds the original amount for each face.
- Removing a wall or fence refunds part of the installed structure's price.
  The selected brush and any wallpaper on the wall do not affect the refund.
- Walls and fences snap along the intended direction and charge for the
  segments between the snapped endpoints, including diagonal drags. Undo and
  Redo also work when adding or removing diagonal segments.
- Desktop map dialogs clear the lot hover card and restore the regular map
  thumbnail while the dialog is open.

- In desktop Build Mode, rejected plant placements upstairs explain that
  the plant needs ground level while the mouse button is held. Successful
  garden plant purchases can be undone and redone with their cost.

- The desktop tutorial uses an animated arrow for its guide targets. The
  Relationships hint shows the neutral portrait of the Sim selected by the
  lesson. Its arrow follows the Relationships tab and the page's final slot
  when the slot is visible.

- The Novato tutorial shows the phone and Career button illustrations in
  their lessons. Tutorial confirmations leave the scene visible behind them.

- Desktop tutorial hints show the portrait of the Sim named in the lesson.
  Use the minimize control to fold a hint and the question mark to reopen it.
  Hints that guide an action stay open without an OK button.

- Desktop Play Options remain usable while a tutorial hint is open,
  including the Reset Tutorial button.

- The desktop Build catalog shows details for unaffordable items. With enough
  funds, selecting an object makes its placement preview available. Brushes stay
  available for edits that cost nothing or return money.
- The Pool and Water tools display their full illustrations in the desktop
  Build catalog.

- Sims and pets resume walking after a turn when they are already slowing
  to stop, keeping their position consistent for nearby Sims.
- Foreground actions such as sitting or reaching use the original animation
  priority after a turn or stop. Saving preserves the active animation's
  composition settings.
- Sim animations follow the original rules for how bones receive each layer
  of a pose and when to hold a keyframe.
- The first frame after opening a lot or starting an idle animation stays
  at the current animation phase.

- In an occupied home, you can place another copy of a catalog item after
  buying it.
- The desktop Buy catalog hides the placement preview while the pointer is
  over the controls and restores it when you return to the lot.
- Buy catalog items at the same price are ordered by their original names
  in the selected language.
- Residential Buy mode offers subcategories when browsing by function or
  room, including the full list for each function. The Back button returns
  to the category list.
- Public lots on New Nintendo 3DS show their own Buy categories and filter
  items by function. Leaving the hand tool returns to the same catalog page.
- The Studio Town Buy catalog uses the Dining, Shops and Miscellaneous
  icons referenced by the installed game data.

- Object shadows line up with the floor tiles beneath them.

- Wall tops use outdoor lighting even where an indoor room is brighter.

- Wall tops at medium zoom cover the floor correctly along the top edge.

- Wall cutaways can update when the mouse moves over the Buy and Build panels.
- Straight walls occlude the shower mosaic more accurately on desktop. Wall
  junctions stay aligned with their adjoining walls at distant zoom.
- Lowered straight wall ends align at close zoom and use the junction depth
  when occluding the shower mosaic on desktop.
- The adjoining wall trim stays visible when a fixed doorway lowers. The trim
  uses local lamp light on the wall side of the doorway.

- Resuming a saved vacation from the neighborhood fades out the map music.

- Magic Town residences play their regional ambient sounds during simulation.

- Saved neighborhood previews respect the shape of the lot’s terrain boundary.
- Straight walls no longer protrude over some diagonal joins as you rotate the camera.

- Importing a family from the import folder asks before replacing the lot or
  moving out its current residents. A family without a house goes to the
  family list. Deleting a staged archive requires a separate confirmation.

- Imported families keep each Sim’s inventory, including magic coins and
  ingredients. The Import Family menu also reads the save profile’s
  `UserData/Import` folder.

- If saving a visit fails, the game keeps the last recorded stay and lets
  you try saving again from the open lot.

- The desktop grass brush repeats according to how long the button is held,
  so slower rendering does not make the brush weaker.

- Canceling a lot's exit prompt keeps the game open when the window sends
  repeated close requests.
- Reopening a household after quitting without saving on Vacation Island
  resumes the saved arrival on the island.
- Recovering an interrupted save preserves earlier rescue copies and keeps the
  current files intact if it cannot set the damaged save aside.
- Finishing the tutorial saves the house and neighborhood together so an
  interruption cannot leave them with conflicting tutorial progress.
- Recovering a saved lot checks that the backup is a lot before replacing the
  active file. If no usable copy is available, the game keeps the recovery files.
- Closing the desktop window after a travel request is accepted offers to quit
  before saving the departure. If a travel save was blocked, Cancel returns to
  the same Retry prompt.

- Object shadows on original grass terrain follow the ground height without
  changing how the terrain and nearby objects overlap.
- Ordinary floor tiles, including sidewalks, stay at the correct height on
  slopes when the camera rotates.
- Centered objects follow the original ground height on slopes, keeping their
  sprites and ground shadows aligned.

- Avoid a crash when the engine exits with ambient sounds still playing.
- Vacation hotels warn the household one hour before checkout and charge for
  another night at checkout time if the household stays.
- Objects that require an empty square check it before creation. A failed
  placement no longer runs the new object's scripts.
- Sims check their pending actions after passing through doors and turn
  before walking when the route requires it.
- In PC Buy and Build modes, picking up a sellable object shows its name and
  resale value. Clicking the panel sells the object and supports Undo.
- Repeated F5 and clicks on the active Options button keep the PC panel
  open. Escape leaves the options visible.
- The game recovers saved preferences after an interruption during writing.
- The Magic Town portal starts a new visit when the player chooses the
  current lot. Reopening the game can resume this trip after departure.

- Empty residential and public lots open for editing at 10:00 while
  keeping the date and seconds from the save.
- On PC, Escape leaves the Vacation Island map open during a trip. Closing
  the game window shows the quit confirmation over the map.
- Unedited older lots can return to the neighborhood without a save prompt.
  Empty names and descriptions are accepted when saving a lot.
- Vacant and public PC lot editors briefly show Paused when switching between
  Buy and Build, and keep the label in Options.
- Sims and animals use the original compass direction when finishing a walk.
- Wandering animals take the current camera angle into account when choosing
  where to go, as in the original game.
- Demolishing or rezoning a lot preserves its ponds and the objects
  marked to stay, including original landscaping and utilities.
- The bulldozer can clear a shipped community lot with outdated visitor
  records and reopen it for editing.
- When a Sim cannot move near someone and the interaction has its own
  fallback, that fallback starts without an extra simulation step.
- In an affected Newbie household, the first toothbrushing action ends after
  one cycle and can resume partway through that cycle after loading.
- On Linux, the language picker opens again when the primary neighborhood save is missing.
- The desktop language picker shows its instructions in Brazilian Portuguese
  when Portuguese is selected. The phone contact picker, moving prompts,
  neighborhood creation prompt and roof choices also use Portuguese.
- Neighborhood recovery prompts and blocked terrain edits use Brazilian
  Portuguese when it is the selected language.
- Clicking a Sim or object with no actions uses the original localized Live Mode tooltip.
- Imported families can save at home after returning from vacation.
- Older vacation saves no longer replay a stalled controller that the lot
  already scheduled for removal.
- Returning from vacation preserves travel expenses and reopens the home lot
  directly, even after leaving without saving at home.
- The Old Town trolley map plays its own music and keeps it as the destination
  loads. Cancelling restores the current lot's audio. The trip home skips the
  opening theme.
- If saving before an Old Town trip fails, the home's audio returns while the
  game waits for you to retry. The trolley music returns when the trip resumes.
- Old Town wall speakers use the music assigned to them in the original game.
- After returning from Old Town, reopening the household goes straight to its
  home and keeps purchases and the current balance.
- The neighborhood treats a household that returned from Old Town as home,
  including when evicting it or changing its lot type.
- The Old Town trolley music fades into Live mode at the original game's rate.
- The Magic Town destination picker plays the expansion's map music and river.
  The visit fades that music and skips the opening theme when returning home.
- Reopening a household after a Magic Town return preserves its purchases
  and balance and goes straight to the home lot.
- Reopening a household after returning from Studio Town by phone goes straight
  home and keeps the Sim's Superstar progress.
- Downtown visits play the destination map's music through taxi loading and keep
  the restaurant's own soundtrack. The opening theme no longer plays on the trip.
- Homes, park lots and beaches play ambient sounds from the installed game data.
  The Sound Effects setting controls these sounds separately from music.
- Reopening a household after returning from Downtown goes straight home with
  the visit's spending and needs changes preserved. Leaving home also returns
  to its neighborhood map.

- Classic household saves can reopen after a saved visitor's family is deleted.
  A greeting already in progress ends, and unrelated actions are kept.
- A higher-priority action waiting in a classic save can interrupt the Sim's
  resumed walk, so commands such as getting a snack start promptly.
- Families with visitors in a native save can be deleted from the family bin.
  The other household keeps its progress and unrelated actions.
- Cooking in a microwave on a counter no longer repeatedly checks the counter
  for fire and resets the Sim.
- Some older saved lots no longer interrupt movement when a Sim walks away
  from a tile shared with another object.

- A family's old visit no longer blocks deletion after the guest has left and
  the host's house has been saved again.
- Deleting a family from the family bin also removes its Sims, their inventory
  and their links to other Sims. A failed save keeps the family available.
- Creating a family preserves the saved data of existing Sims. An interrupted
  save can recover without leaving extra character files behind.
- The PC Shadows option draws furniture and scenery shadows on slopes as well
  as flat ground and floors. Sims' shadows follow the height of the terrain.

- Turning off spatial lighting in the in-lot graphics settings keeps the
  ambient room lighting used by fallback materials.

- Visiting Sims can no longer switch to Buy or Build mode on public lots.
  On PC, opening a public lot from the map starts with the catalog collapsed.
  Placing a new catalog item there keeps a copy ready for another placement.

- Moving a window can reuse its own wall position. On PC, the warning for a
  missing support disappears on release, and Escape cancels an in-place
  rotation before release without moving the furniture or its contents.
- Pool edits update the dry border and preserve flooring underneath. Build Mode
  can undo and redo pool edits, and ordinary flooring leaves pool water intact.
- Saving an occupied home keeps its latest edits and household funds together
  if a file write fails.
- Studio Town lots with leftover references to deleted objects open for visits
  and editing. During a Studio Town visit, use the public phone to return home
  before saving. Studio Town and Old Town visit warnings use the installed translation.
- Sims keep the fame progress from signing with an agent when they travel to
  Studio Town. The visit uses the destination lot's calendar date.

- Old Town community visits use the visit-specific exit warning and keep the
  home clock where it was before the trip. Use the public phone to go home
  before saving. Community lots still save normally when edited from the map.

- Leaving a public lot without edits returns directly to its map. After an
  edit, the PC save dialog lets you keep or discard the changes and update the
  lot's name and description.
- A vacant home uses the editable lot form too. Saving updates its purchase
  price, and returning to the map after saving skips a second prompt.
- The Studio Town editor can save lots that contain an old placeholder object
  and reopen them with their edits intact.
- Public-lot catalogs let you narrow a category by object type and return to
  the category list.
- Undo and redo floor, straight wall, wallpaper, and standard door and window
  placements in order on PC. In occupied homes this also restores the associated
  cost or refund. A door or window also stays selected for another placement
  while there are sufficient funds and its preview hides over the controls.
  You can undo and redo without releasing a new catalog item from the cursor.
  Empty homes and public lots keep their own build history.
- Cutaway walls repaint consistently as the pointer moves. The renderer
  refreshes the affected area, including wall ends and corners.
- Cutaway walls follow the rooms recently pointed at. In Live mode they
  also reveal the selected Sim, even when the cursor stays still. Turning
  the camera keeps the pointer's room selection, and changing floors starts
  a new selection. Dragging furniture in Buy mode keeps the cut in place
  until the mouse button is released. Landscaping refreshes the cutaway
  after the new terrain is applied.
- Pressing Space to select the next Sim also focuses the camera on that
  Sim and shows their floor. Floors can still be changed manually.
- Speed shortcuts and HUD buttons remember the next running speed in Buy,
  Build, and Options while the lot stays paused.
- Reset the tutorial from Gameplay Options. The previous household moves to
  the family bin with its residents and the value of its home.
- Continue a trip saved in the PC DVD edition by selecting the travelling
  household's home on the neighborhood map.
- On classic saves, interruptible idle animations can give way to a Sim's
  queued action without waiting for the clip to finish.
- Newspapers and tabloids delivered outdoors offer Bring In when the original
  object rules allow it.
- Sims consider the advertised benefits of an action even when its name changes,
  including the meal options on the fridge.
- After loading a classic save, pets resume running and finish their turns.
  Cats playing tag now face the path before starting the next run.
- Sims can find an available place at a dining table even when another
  Sim is using a different part of it.
- Sims can plan a path while seated and leave the chair to reach another object,
  including a bed.
- Preserve the saved position information used by pathfinding for carried and
  off-lot objects. Prevent a crash when a path check moves or contains an object.
- Saving and reopening preserves the object traversal order and room-manager
  history used by pathfinding. Full original-game continuation remains under
  comparison; sharing new saves requires updated builds on every device.
- Autonomous action scoring now applies the original room-dependent adjustment
  after an action's checks. Objects in another room no longer advertise the
  same room benefit as nearby objects.

- Newly created objects run their setup in the original order, including
  grouped objects and objects created by another object's script.
- Saving a paused game preserves objects waiting to be removed. Reopening keeps
  their state and finishes removal when play resumes. New saves require the
  updated engine on every device sharing them.
- New walking paths use the original corner sampling, position constraints and
  separate steering and stationary-turn rules. Some pathfinding and final-step
  differences remain under comparison.
- Imported classic saves can resume ordinary walking while preserving queued
  actions and progress. More complex continuation remains under comparison.
  Older native saves keep their recorded motion policy on load.
- Destination checks use the requested footprint and candidate direction, then
  restore the Sim's heading and clear the temporary footprint extension.

- New character animations and walks use the original duration-based clock and
  movement metadata. Animation events keep their owning character layer. Existing
  native saves retain their previous animation and route timing until replaced;
  new saves require an updated engine on every device sharing them. Some walking,
  turning and animation-layer differences remain under comparison.

- Ordinary walking destinations no longer add random score noise that shifts
  later scripted choices.

- The simulation sees the selected Live, Buy, Build or Options mode instead of
  the mode left in the house file. Opening a house also respects its saved Pause
  state; switching panels keeps that preference.

- Lot loading recognizes the original global controller types, including gift
  tokens, and lets their scripts handle residential or public lots. Old catalog
  caches rebuild automatically. Saved native snapshots retain their own objects.

- Random choices during simulation use a saved sequence separate from setup
  and menu checks. Disabled objects no longer advance it without a scripted
  random choice. Existing native saves migrate to the separated states.

- Classic saves load current and previous needs in the original order. Existing
  OpenDollhouse saves retain their values. New saves require an updated engine
  on each platform; older builds refuse them instead of swapping the values.

- Original residential saves restore their saved random state, and saving keeps
  that state up to date. Non-residential reseeding remains under comparison.
- Free Will reaches the simulation when loading or toggling the option. Changing
  unrelated settings preserves the script state used by the original game.

- Scripted object removal waits until the current simulation round finishes,
  allowing eating to finish before its food is removed. Removing a used object
  preserves unrelated pending actions instead of clearing the whole queue.
- Improved nearby positioning, including diagonal requests, facing, wall and
  terrain checks. Full movement parity remains under comparison.
- Repeated terrain edits and saves refresh the terrain data used by movement.
  Current native saves also retain the new routing rules without recreating
  previously removed background objects when reopened.
- Saving retains the full household balance and daily expense history,
  including the tested transition to a new day.
- Sims release objects when their interaction returns, instead of leaving
  stale use counts and occupied space that can block the next action.
- Reopening a saved house no longer rejects an in-progress route just because
  its door connections have not yet been registered during loading.
- New objects receive the current game date. Existing objects retain their
  saved creation date and value when loaded.
- Sims retain their requested and occupied space while walking, turning and
  sitting. Saving and reopening preserves that space and the pending route.
- Job dialogs use the game's localized offers, titles, descriptions and time
  formatting instead of a generated English offer.
- Bills no longer charge for Sims and objects retained outside the lot.
  Their off-lot state also survives saving and reopening a house.
- Loading original-game saves preserves inactive characters and scheduled
  waits instead of immediately running every retained character. Saving and
  reopening keeps the simulation counter and the updated waiting state.
- The first decrease in needs after loading an original-game save uses the
  original simulation counter and initial timing.
- Selecting an unchanged roof style or pitch no longer rebuilds the roof.
- Loading terrain preserves the final byte of literal data and the authored
  edge heights when changing the camera direction or previewing construction.
- Restored the family-friend counter beside the household funds, using the
  original mutual-friendship rule and counter typeface.
- Transparent objects and overlapping lit and unlit parts keep their appearance
  when the renderer rebuilds or reuses their cached images.
- In-lot audio settings use the original eleven volume positions and gain curve.
  Background simulation preserves the player's selected speed and pause state.
- Lighting preferences do not change room satisfaction. Auto Centering controls
  scripted event focus while preserving explicit camera commands.
- Settings captions support illustrated help, including manual help with Quick
  Tips off. Clicking an open settings category closes it, as in the original.
- Corrected priority, waiting and cancellation in ordinary action queues.
  Cancelling a pending command removes it; a running action finishes its cleanup.
  Internal cancellation commands stay out of the player's action bar.
- Loading an original-game queue no longer marks an action as cancelled merely
  because another command has a higher priority. Saves retain the instruction's
  waiting state in the existing continuation format.
- Autonomous choices respect each Sim's action thresholds and rank needs
  without rounding. Action order, tied scores, species and burning-object
  checks follow the original rules in the corrected selection paths.
- Room satisfaction uses the original floor, wall, lighting and object
  calculations, including diagonal rooms and changes made while playing.
- Scripts receive the original day, dusk, night and dawn periods instead of
  treating every hour as daytime.
- Needs retain fractional values during simulation and saving. Sleep, comfort,
  social needs, eating and mood follow the original calculations and game data.
- Actions preserve simultaneous changes to the same need in their original
  order. Clearing a change no longer leaves progress that can cause a sudden
  jump when another action starts.
- Updated saves preserve precise needs and active changes. Previous native
  saves remain readable, but the new continuation format requires an updated
  engine on every device that opens a newly saved game.

## [0.0.1](https://github.com/zenaror/opendollhouse/releases/tag/v0.0.1) — 2026-11-15

First experimental release. Download availability and the source revisions
used for each platform are listed in the release notes.

### Added

- Experimental packages for Linux, Windows, macOS Intel and Apple Silicon,
  Android, New 3DS, Vita and Switch, with platform instructions. Testing varies;
  see the [current status](docs/status.md#other-platforms).
- PC launchers that find the game data without arguments, with saves and cache
  separate from the original installation.
- Initial support for languages, audio, inventory, classic custom content and
  expansion activities, still subject to bugs and behavior differences.
- A first-run language chooser on Vita, Switch and New 3DS. Hold L while
  launching to choose again. Existing neighborhoods keep their saved progress.
- Touch and controller input in the Vita and Switch adapters; external Android
  controllers with touch input preserved. The Vita rear touchpad's left and right
  halves act as L2 and R2.
- Optional Linux tool to prepare game indexes before copying them to a handheld,
  including the selected language's Buy catalog.
- Loading, performance and failure logs, including periodic performance
  measurements on Vita, Switch, Android and New 3DS in `opendollhouse.log`.
- MPL-2.0 for authorized original contributions, with credits, notices and
  corresponding sources in the packages.

### Changed

- The startup picture, music and scrolling messages begin while the game prepares
  the neighborhood. Startup honors custom pictures and music from the installation
  and uses the selected language for the picture, with an English fallback.
  Entering a lot shows an hourglass on PC or a loading notice
  on handhelds. Expansion trips use their original destination artwork.

- When entering a home, the game looks up the outfits its residents wear.
  Custom outfits outside the game index are discovered as needed. The household
  bar reads each resident's face strip independently.
- Switch draws the lot and menus at 800×600 at every zoom level. Vita draws
  the lot at 400×300 at the two closer zooms and keeps the menus at 800×600.
- The engine draws furniture at its original size with less work and reuses
  unchanged control panel artwork. Vita and Switch also update smaller parts of
  the screen when an object moves.
- The handheld Buy catalog reads fewer files when opening a category. Importing
  a neighborhood also skips repeat checks on files the game has already found.
- Documentation organized for milestone 1 players: installation, controls,
  saves, help and limitations. Public contribution instructions are separate
  in `docs/ai_agents/`.
- Public repository documentation and contribution guides are now in English.
  In-game language selection and support for other languages are unchanged.
- Contributor guidance now explains the milestones and PR review criteria,
  keeping the original experience separate from reference-specific QoL changes
  and modernization.
- PC interface restores original panels and resources, including options,
  inventory, interests, needs and help. Presentation still has differences
  and needs further polish.
- Create-a-Sim preview adjusted for adult and child proportions, pose, automatic
  rotation and animation according to the original reference.
- Vita and Switch images adjusted to keep a centered 4:3 aspect ratio without
  stretching or clipping the bottom panel. Device confirmation is still pending.
- Vita and Switch audio continues processing when drawing takes longer.
  This does not confirm that choppy audio on the devices has been resolved.

### Fixed

- Fixed a Vita crash when a sound played from a Sim on a lot.
- Collecting MagiCoins shows their count in magenta. Buying food from a fridge
  shows the price once, while the household pays the usual amount.

- Vita and Switch reuse pixels already on screen when only part of the picture
  changes. The engine also skips drawing triangles for parts of Sims that
  are entirely outside the view.
- Vita and Switch use the resident’s existing portrait in the action wheel.
  Moving the stick no longer checks each object for possible interactions.
- Vita and Switch now use the 3DS limit on simulation time spent between input
  updates. Both start with simpler terrain and Sim shadows off. Existing
  handheld profiles switch to the new defaults once.
- Restored the residents of classic lots that refer to a family's earlier
  character IDs, including the Charming family.
- Fixed saving Old Town lots opened for building when the saved clock was
  partway through a minute.

- Vita and Switch reuse unchanged parts of the lot while Sims move. The
  neighborhood map keeps its roof fades and animated water while drawing
  fewer pixels. New Vita and Switch profiles start with Sim shadows off;
  players can enable them in the graphics options.
- Loading the original cursor art reads each small file once. The family
  selector and control panel reuse prepared artwork, and the handheld portrait
  reader caches appearance names in the private cache directory.

- Portable resource readers keep a limited number of files open during previews.
  File-open failures now include the path and system error in the log. Preview
  discovery avoids unnecessary file checks while retaining deep custom content.
- Reduced repeated interface, portrait and text-table file reads, bitmap scaling
  work and action-menu image copies on Vita and Switch, preserving the original
  layout. Added measurements for the first frame when entering a house.
  Physical-device performance still needs confirmation with the updated builds.
- Vita and Switch reuse unchanged control-panel artwork and send smaller screen
  updates for highlights, portraits and counters. The family picker reuses its
  current page until the contents or selection change. Dialogs in the neighborhood,
  family editor and live mode reuse their original artwork.
- Fixed the magic starter package delivery in translated games: the Mystery Man
  now wears his own costume and keeps his localized name.
- Vita house-loading crash caused by unsupported integer formatting in its
  system library. Log capture now handles both kinds of SDK output streams;
  periodic input measurements help investigate stalls on the device.
- macOS packages no longer force Brazilian Portuguese. They offer the shared
  first-run language choice, remember it and include `ChooseLanguage.command`
  to select another language without command-line arguments.
- Saved lot thumbnails preserve their proportions and reflect yard changes,
  avoiding dark grass bands, clipped trees and fragments of street objects.
- House loading and character records corrected for expansion formats.
  Import preserves existing families, houses and deletions.
- Saving and loading corrected in cases involving active actions, pending
  questions, removed visitors and objects contained in furniture. This does
  not guarantee universal save compatibility with the original game.
- Buying, building and travel received fixes for catalogs, placement, object
  preservation and returning travelers. Some combinations still need testing.
- Portraits, action queues, locale-specific clocks, lighting on mirrored objects
  and needs panels received presentation fixes.
- Magic coins are no longer clipped in family selection; career, personality
  and object information and descriptions were restored from game data.
- Family selection and pet names corrected to preserve identities and
  responses when saving and continuing.
- Characters leaving a lot are no longer brought back to the mailbox. Also
  corrected Drew's departing car movement and Japanese needs-panel spacing.
- Vita and Switch file paths corrected to find player-provided neighborhoods,
  keeping saves separate from game data.

For installation and updates, see the [player guide](docs/README.md).
Builds remain experimental; a fix in one playthrough does not validate every
combination in the game or every device.
