# How VisiWM themes are built

This guide is for making a theme by hand. It covers where themes live, every
key the theme loader reads, how pictures are cut and stretched, what the loader
does with mistakes, and what a theme can use today. Everything here
was checked against `src/theme.c` and `src/theme.h` on 2026-12-27.

[theme-reference.conf](theme-reference.conf) covers the same keys as a
commented sample file. This guide adds the rules behind them.

Anything marked **NOT YET** isn't built. Each one names the milestone it
belongs to.

---

## 1. Where themes live and how one is picked

A theme is a folder holding a `theme.conf` and its PNG pictures. The folder's
name is the theme's name.

Your settings pick the theme by folder name. That's `Theme = "..."` in the
first section of `~/.config/visiwm/visiwm.conf`, and the default is
`"gunmetal"`. VisiWM looks in these places in order, and the first folder that
holds a `theme.conf` wins:

1. `~/.config/visiwm/themes/<name>/` (or `$XDG_CONFIG_HOME/visiwm/themes/`).
2. `themes/<name>/` in the source tree, so a build can run without installing.
3. The installed themes: `/usr/local/share/visiwm/themes/<name>/` with the
   default prefix.

A theme name can't contain `/` or be `..`. If you give a bad name, or no
folder matches, VisiWM logs a warning and uses the plain built-in theme.

**To start a theme of your own:**

```sh
mkdir -p ~/.config/visiwm/themes
cp -r ~/Projects/VisiWM/tests/themes/smoke ~/.config/visiwm/themes/mytheme
```

Then set `Theme = "mytheme"` in `~/.config/visiwm/visiwm.conf`. You
only need the keys you change there; the installed file supplies the rest.

### Reloading after an edit

VisiWM can reload while it runs, with no need to log out:

```sh
visiwm-ctl reload
```

The `Reload` action does the same, so you can bind a key to it. No key is
bound by default; for example, add `Mod+Shift+R = "Reload"` to your Keys
block.

A reload re-reads both the settings and the theme, and redraws every window
frame with the new theme.

**A reload is all or nothing.** If the settings or the theme have even one
mistake, nothing changes. `visiwm-ctl` prints
`error: N mistakes in the settings or theme; nothing changed`, and the log
lists each mistake. Fix them and reload again. This lets you edit a theme
without ever being left with a half-applied one.

Startup works differently. When VisiWM starts, it loads what it can and
skips the bad parts, so you always get a desktop.

---

## 2. How a theme file is written

```
Section {
    Key = "value"      # a comment
    Inner { Key = "value" }
}
```

- Every value is in double quotes.
- `#` starts a comment, unless it's inside quotes.
- Section and key names ignore case, but the conventional spelling is used
  here.
- If a key appears twice, the last one wins.
- Nested blocks are named with dots in error messages, for example
  `Popup.Item` or `Buttons.Close`.

**Units.** Sizes are logical pixels, meaning pixels on a normal-density
screen. Four numbers always mean **left top right bottom**. Whole numbers must
be between -100000 and 100000, and most keys also refuse negative numbers.

**Colors.** Write `"#rrggbb"`, or `"#rrggbbaa"` to set the opacity, where
`aa` runs from `00` (clear) to `ff` (solid). `Color` and `Colour` are both
accepted wherever a key is named that way.

**Positions.** These are measured from the **outer edge of the frame
picture**. That includes any empty room you leave around the frame for a
painted shadow.

---

## 3. Every section and key

The defaults below are the built-in values a key takes when you leave it out.

### Theme

| Key | Type | Default | What it does |
|---|---|---|---|
| `Name` | text | the folder name | The name shown in the log. |
| `Format` | `1` or `2` | — | The format version. Both read the same keys. A higher number logs a warning, and the loader still reads what it can. |

### Frame — the window border

The frame is **one picture of a whole window border**, cut into nine pieces
(see §4), or a **texture drawn in code**, with no picture at all (see
Textures below).

| Key | Type | Default | What it does |
|---|---|---|---|
| `Focused` | PNG or block | **required** | The frame of the window that has focus: a picture, or a block of texture keys such as `Focused { Background = "#334455" Bevel = "Raised" }`. If neither is there, or the picture is broken, the whole theme falls back to the plain built-in frame, buttons and layout, and keeps only its colors and fonts. |
| `Unfocused` | PNG or block | `Focused` | The frame of the other windows. A block starts from the `Focused` block, so give only what differs. |
| `Attention` | PNG or block | `Focused` | The frame of a window that wants attention (urgent). |
| `ImageScale` | number, 0.25–8 | `1` | How much bigger than their drawn size the pictures are. Use `2` to make double-size art that stays sharp on high-density screens. It applies to every picture in the theme. |
| `Border` | 4 numbers | `4 26 4 4` (built-in) | How thick the frame is on each side. The app's window sits inside this. |
| `Slice` | 4 numbers | the same as `Border` | Where the picture is cut into nine pieces (§4). Not used by a texture. |
| `Fill` | 1 or 4 words | `Stretch` | How each edge strip fills its length: `Stretch`, `Tile`, `Center` (at its own size in the middle) or `Grow` (in the middle, longer on a longer edge). Four words set left, top, right and bottom; one word sets all four. |
| `MinimumSize` | 2 numbers ≥1 | `100 40` | The smallest app area a window can be resized to, as width and height. |
| `ClickThrough` | percent, 0–100 | `0` | Frame pixels fainter than this let clicks pass to whatever is below. See §5. |
| `Opacity` | 1 or 2 percents, 10–100 | `100` | The whole window, the app too. Two set it with focus and without: `"95 85"`. A window rule's `Opacity` comes on top. |

Use either pictures or blocks for the frame's states, not a mix. If the
`Focused` block is there, the frame is drawn in code and the pictures are
skipped, with a warning for any picture given beside a block. A texture
frame fills the whole frame area, under the app's window; it starts from
the built-in frame's colors (`#334a63`, a 1 px `#0d0d0f` border).

### Textures — boxes drawn in code

Every box VisiWM draws without a picture is a texture: the frame and
titlebar when they use blocks, and every popup, menu and dialog box that has
no `Picture`. These keys work in all of them:

| Key | Type | Default | What it does |
|---|---|---|---|
| `Background` | color | per box | The fill, or where a gradient starts. |
| `BackgroundTo` | color | `Background` | Where a gradient ends. Giving `Background` alone also resets this, so a plain color stays plain. |
| `Gradient` | word | `None` | How `Background` blends into `BackgroundTo`; see the list below. |
| `BorderColor` (`BorderColour`) | color | per box | The outline. |
| `BorderWidth` | number | per box | How thick the outline is; `0` for none. The gradient and bevel sit inside it. |
| `Bevel` | `None`, `Raised` or `Sunken` | `None` | `Raised` lights the top and left edges and shades the bottom and right; `Sunken` the other way round. |
| `Radius` | number | `0`; 6 for the tint of a `Hover` the theme leaves out | How round the corners of a code-drawn box are. Only in blocks that also take a `Picture`, whose corners are its own. |
| `BevelWidth` | number, at most 64 | `1` | How wide the bevel is. |
| `BevelLight`, `BevelDark` | color | `#ffffff40`, `#00000059` | The bevel's two colors. They're translucent by default, so they work over any background. |

`Gradient` takes:

- `Horizontal`: `Background` on the left, `BackgroundTo` on the right.
- `Vertical`: top to bottom.
- `Diagonal`: top left to bottom right. `CrossDiagonal`: top right to bottom left.
- `MirrorHorizontal`: `Background` at the left and right edges, `BackgroundTo` down the middle. `MirrorVertical`: the same from the top and bottom edges, for a rounded bar or pipe.
- `Rectangle`: `Background` at all four edges, `BackgroundTo` in the middle, with square contours.
- `Radial`: the same, with round contours.

Colors may be translucent (`#rrggbbaa`), so a gradient can fade glass into
nothing. Textures are drawn at whatever size the box is, so a gradient
always runs edge to edge, with nothing stretched or cut. Example:

```
Frame {
    Border = "4 24 4 4"
    Focused { Background = "#3a4650" BackgroundTo = "#1c2228"
              Gradient = "Vertical" Bevel = "Raised" BorderWidth = "1"
              BorderColor = "#000000" }
    Unfocused { Background = "#2e2e2e" BackgroundTo = "#1e1e1e" }
}
Titlebar { Top = "2" Height = "20"
           Focused { Background = "#ffffff18" BackgroundTo = "#ffffff00"
                     Gradient = "MirrorVertical" } }
```

### Titlebar — the area you drag to move a window

| Key | Type | Default | What it does |
|---|---|---|---|
| `Left`, `Right` | number | `Border` left and right | How far the drag area is from each side of the frame. |
| `Top` | number | `0` | Where the drag area starts, measured from the top of the frame. |
| `Height` | number | `Border` top | How tall the drag area is. |
| `Width` | `Full` or `Title` | `Full` | `Title` shrinks the area to fit the title text, for a tab that hugs the name. The area starts at `Left` and never passes `Right`. |
| `Focused`, `Unfocused`, `Attention` | PNG or block | none | Optional pictures or texture blocks drawn over the frame in this area, as in Frame. A titlebar block starts transparent. Leave them out if the frame already shows the titlebar. With tabs, each tab is drawn with them; the tabs not shown use `Unfocused`. |
| `Slice`, `Fill` | as in Frame | | Used only when a picture is given. |

Any solid part of the frame outside the resize zones also moves the window.

### Title — the window's name

| Key | Type | Default | What it does |
|---|---|---|---|
| `Left`, `Right` | number | Titlebar `Left`/`Right` + 6 | The text stays between these two. If it's too long, it's cut short with "…". |
| `Middle` | number | the middle of the titlebar | The height, from the top of the frame, of the middle of the text. |
| `Align` | `Left`, `Center` (or `Centre`), `Right` | `Left` | Where the text sits between Left and Right. |
| `Font` | Pango font text | `Sans Bold 10` | For example `"Noto Sans, Sans Bold 13px"`. List fallback fonts before the size, separated by commas. |
| `Focused`, `Unfocused` | color | `#ededed`, `#999999` | The text color of the focused window and of the others. |
| `Attention` | color | `Focused` | The text color of an urgent window. |
| `Shadow` | `"#color X Y"` or `none` | `none` | A copy of the text in this color, moved X and Y pixels and drawn underneath. X and Y must be between -100 and 100. |

### Shadow — a soft shadow drawn by VisiWM

| Key | Type | Default | What it does |
|---|---|---|---|
| `Radius` | number, 0–100 | `0` (no shadow) | How far the shadow spreads. A value over 100 is lowered to 100. |
| `Color` | color | `#00000080` | The shadow's color and opacity. |
| `Offset` | 2 numbers, -100–100 | `0 0` | How far the shadow is moved, in X and Y. |

Menus, the systembar's start menu included, have the same shadow as windows.
The shadow never takes clicks. It isn't drawn under fullscreen windows, under
fully maximized windows, or under windows without a VisiWM frame. A shadow
painted into the frame picture works too. Smoke paints its own and leaves this
section out.

### Blur — what shows through the glass

| Key | Type | Default | What it does |
|---|---|---|---|
| `Radius` | number, 0–64 | `0` (no blur) | How soft the blur behind the glass is, in logical pixels. A value over 64 is lowered to 64. |
| `Frost` | color | none | Without live blur only: laid under the glass where a window, panel or anything but the desktop is behind it. Leave it out for clear glass there. |
| `Glass` | percent, 1–100 | `50` | How opaque a pixel must be to count as glass. Fainter pixels, such as a shadow painted into the frame, show the desktop sharp. |

Glass is any pixel of a frame, titlebar, menu, popup, dialog, systembar or
start menu picture that is at least `Glass` percent opaque but not fully
opaque. Behind it shows a blurred copy of whatever is really there: the desktop, other windows,
panels. It is drawn again only when something behind the glass changes, so
an idle desktop costs nothing. A window's own area inside its frame is left
alone: a see-through terminal stays the terminal's business.

Where live blur can't run (`General { LiveBlur = "no" }`, or a renderer
that can't read back what it draws), the glass blurs only the wallpaper:
over the desktop it shows the wallpaper blurred, and over anything else
(a window, a panel, a wallpaper another program draws) the `Frost` instead,
never the wallpaper. Glass never shows a blurred copy of something that
isn't there. If the user sets `General { Blur = "no" }`, or the theme has
no Blur section, the glass is drawn plain.

### Lock — the lock screen

VisiWM covers every screen while the session is locked. `swaylock` draws its
ring on top and checks the password.

| Key | Type | Default | What it does |
|---|---|---|---|
| `Color` | color | `#000000` | The cover, under everything else here. |
| `Abandoned` | color | `#4c0000` | Used instead if the lock program has died without unlocking. The session **stays locked**. |

| `Wallpaper` | `yes`, `no` | `yes` | Show the wallpaper on the cover. Only the one VisiWM draws, never a window. |
| `Blur` | pixels, 0 to 64 | `24` | How far the wallpaper is blurred. `0` leaves it sharp. |
| `Shade` | color | `Color` at 40% | Drawn over the wallpaper, to calm it down. |
| `Font` | font | `Popup`'s | The words in the ring. swaylock takes the family only, not the weight, and sizes it to the ring. |
| `Radius` | pixels, 10 to 400 | `90` | The ring's size. |
| `Thickness` | pixels, 1 to 100 | `8` | The ring's width. |
| `Fill` | color | `Popup`'s, 85% | Inside the ring. From a picture: its average color. |
| `Ring` | color | `Popup`'s text, 25% | The ring at rest. |
| `Text` | color | `Popup`'s text | The words. |
| `Key` | color | `Menu.Selected`'s | The part of the ring that lights up for each key, and the whole ring while the password is checked. From a picture: its average color. |
| `Erase` | color | `Popup`'s text | The same, for Backspace and for clearing the password. |
| `Wrong` | color | `#d94033` | The ring and its words after a wrong password. |

`Color` and `Abandoned` are always fully opaque, and any opacity you give is
ignored. This is deliberate, for safety (§19): nothing on your desktop may
show through a locked screen, whatever a theme says.

A user with a swaylock config of their own (`~/.config/swaylock/config`)
gets that instead of the ring's keys here.

### Wallpaper — the picture the theme suggests

A theme may suggest a wallpaper. The user's own `Wallpaper` settings in
visiwm.conf win over it, key by key, so a theme suggests and the user
decides. A wallpaper picked in the menus holds until the next theme is
picked: then the new theme's picture shows, or its `Color` if it has none.

| Key | Type | Default | What it does |
|---|---|---|---|
| `Image` | file | none | A PNG or JPEG in the theme's folder. Up to 8192×8192, checked before it is read. |
| `Mode` | word | `Fill` | `Fill` covers the screen and crops; `Fit` shows all of it with `Color` round it; `Stretch` ignores its shape; `Tile` repeats it; `Center` shows it at its own size. |
| `Focus` | `"X% Y%"` | `"50% 50%"` | The point kept in view when `Fill` crops (and where `Fit` and `Center` sit). `"0% 0%"` is the top left. |
| `Color` | color | `#2b3036` | Under the picture, and in its place when there is none or it can't be read. Always opaque. |

A picture that's missing or broken leaves the color and a line in the log;
it never stops the theme loading.

### Gtk — the GTK theme for apps

A theme can bring a GTK theme, so apps match the frames. VisiWM switches GTK
apps to it when the theme is chosen, and gives the user's own GTK theme back
when a theme without one is chosen or VisiWM exits. `GtkThemes = "no"` in
visiwm.conf leaves GTK apps alone.

| Key | Type | Default | What it does |
|---|---|---|---|
| `Theme` | text | none | The GTK theme's name. Put its folder in the theme, as `gtk/<name>/` (holding `gtk-3.0/gtk.css` and `gtk-4.0/gtk.css`), and VisiWM links it into `~/.local/share/themes`; or name one that is installed. A copy already there is used as it is. |
| `Colors` | word | none | `Dark` or `Light`: what apps that choose their own colors, such as new GNOME apps and web pages, are told to use. |

VisiWM changes `gtk-theme` and `color-scheme` in GNOME's settings
(`org.gnome.desktop.interface`), so it needs `gsettings`. Open Wayland apps
change at once. New GNOME apps (libadwaita) take only the dark or light
choice. X11 apps don't read these settings.

### Terminal — the colors and padding for terminals

Terminals aren't GTK apps, so a GTK theme doesn't reach them. VisiWM gives
these colors and the padding to foot instead. A window that is already open
keeps its look; one opened after the theme is chosen gets the new one (with
`foot --server`, once the server is restarted). `TerminalColors = "no"` in
visiwm.conf turns this off, padding included. The font isn't the theme's: it is
`TerminalFont` in visiwm.conf.

| Key | Type | Default | What it does |
|---|---|---|---|
| `Background` | color | the GTK theme's `theme_base_color` | Behind the text. The one color that may be see-through (`#rrggbbaa`). |
| `Text` | color | the GTK theme's `theme_text_color` | Text with no color of its own. |
| `Cursor`, `CursorText` | color | text and background, swapped | The cursor, and the letter under it. |
| `Selection`, `SelectionText` | color | the GTK theme's `theme_selected_bg_color` and `theme_selected_fg_color` | Selected text. |
| `Black`, `Red`, `Green`, `Yellow`, `Blue`, `Magenta`, `Cyan`, `White` | color | foot's own | The colors programs such as `ls` choose from. |
| `BrightBlack` … `BrightWhite` | color | foot's own | The same eight, brighter. |
| `Padding` | 2 numbers | foot's own, `0 0` | Room between the text and the window's edges: left and right, then top and bottom. Two numbers, not the usual four, as foot can't tell left from right. At most 256. It has the color of `Background`. |

The GTK defaults are read from `gtk/<name>/gtk-3.0/gtk.css` in the theme:
`@define-color` lines that hold `#rgb`, `#rrggbb` or another color's
`@name`. Without a GTK theme there, foot's own colors stay. foot's 16 colors
are made for dark backgrounds, so a light theme should set its own.

**With your own `~/.config/foot/foot.ini`,** foot reads only that. Add this as
its first line; what you set below it wins:

```
include=~/.local/state/visiwm/foot-colors.ini
```

The file was called `foot-colours.ini` before 0.1.0. That name is still written
for now, but will go in a later release, so change the line if you have it.

Without one, there is nothing to do: VisiWM puts a folder of its own first
in `XDG_CONFIG_DIRS`, whose `foot.ini` includes the system's and the theme's.

### Buttons

There's one block per button inside `Buttons { }`. A button whose block is
left out isn't shown. In a theme with no usable frame picture, the built-in
Close, Maximize and Minimize buttons are shown instead.

Button names: `Close`, `Maximize`, `Minimize` (`Iconify` also works),
`Shade`, `Menu`, `Sticky` and `Above`.

| Key | Type | Default | What it does |
|---|---|---|---|
| `Left` or `Right` | number | `Left = 0` | Where the button is, measured from that edge of the frame. If both are given, `Left` wins and a warning is logged. |
| `Top` | number | `0` | Where the button is, measured from the top of the frame. |
| `Size` | 2 numbers ≥1 | `16 16` | Width and height. |
| `Normal` | PNG | **required** | The resting picture. Without it (and without a `Strip`), a plain button is drawn and a warning is logged. |
| `Hover`, `Pressed` | PNG | fall back to `Normal` | The pictures for when the pointer is over the button and when it's pressed. |
| `Unfocused`, `UnfocusedHover`, `UnfocusedPressed` | PNG | the focused picture for the same state | The same three states on an unfocused window. |
| `Toggled`, `ToggledHover`, `ToggledPressed` | PNG | see below | Used while the button's state is on: maximized, shaded, sticky or above. |
| `Strip` | PNG | — | Six equal pictures side by side: Normal, Hover, Pressed, Unfocused, UnfocusedHover, UnfocusedPressed. |
| `ToggledStrip` | PNG | — | The same six for the toggled look. |

When a button has both a strip and separate files, the separate files win. A
missing toggled picture first borrows another toggled picture, then the plain
picture for the same state, so a maximized window doesn't lose its "restore"
look on hover.

### Resize — where you can grab to resize

| Key | Type | Default | What it does |
|---|---|---|---|
| `Sides` | 4 numbers | `0 0 0 0` | Where the frame's real edges are, ignoring the empty shadow room and any ornaments that stick out. |
| `Outside`, `Inside` | 4 numbers | `0 0 0 0`, `4 4 4 4` | How far the grab zone reaches outside and inside those edges. |
| `Corner` | number | `16` | How long the corner zones for diagonal resizing are. |

Zones that are too thin are widened: at least 4 px inside each edge, and up to
4 px outside where there's room. Corners are at least 8 px long. This means a
theme can never make a window impossible to resize.

### Popup — key-chain hints, the workspace popup and the Alt-Tab list

One section styles every popup VisiWM draws today:

- the keys typed so far in a key chain;
- the workspace popup, which shows a name above a grid of workspaces;
- what to do, then the size, while picking an area for a screenshot;
- the window list that `NextWindow` (Alt-Tab) shows, each with its app's icon.
  If they don't all fit, lines such as "5 more", in the popup's `Text`, stand
  above and below.

A popup holds a title line, a list of rows and a grid of cells, `Spacing`
apart. Each of the three is optional.

Every box in a popup is drawn the same way. If it has a `Picture`, it's cut
nine-slice with `Slice` and `Fill`, as in Frame. If not, it's a texture:
`Background` inside a frame `BorderWidth` thick in `BorderColor`, with any
of the gradient and bevel keys from Textures above. The tables below list
only `Background BorderColor BorderWidth`, but each of these blocks takes
all the texture keys.

| Block | Keys | Defaults |
|---|---|---|
| `Popup` | `Picture Slice Fill Background BorderColor BorderWidth Padding Spacing Font Text` | background `#1f1f1feb`, border `#808080` 1 px, padding `10 6 10 6`, spacing 6, font `Sans 11`, text `#ededed` |
| `Popup.Item` (a row) | `Picture Slice Fill Background BorderColor BorderWidth Padding Text IconSize` | nothing drawn behind the row, padding `6 3 6 3`, text the same as the popup's, icons 24 px (0: none), the left padding away from the text |
| `Popup.Selected` (the chosen row) | `Picture Slice Fill Background BorderColor BorderWidth Text` | background `#4a6b9e`, text `#ffffff` |
| `Popup.Cell` (one workspace) | `Picture Slice Fill Background BorderColor BorderWidth Size Gap` | size `24 16`, gap 4, background `#404040`, border `#808080` 1 px |
| `Popup.CurrentCell` (the workspace shown) | `Picture Slice Fill Background BorderColor BorderWidth` | background `#4a6b9e`, border `#d9d9d9` 1 px |

### Outline — round the window Alt-Tab has picked

Drawn over the window's edges, inside them, while Alt is held, and round the
area or window a screenshot would take. It takes the
same keys as the boxes above: `Picture Slice Fill Background BorderColor
BorderWidth` and the texture keys, such as `Radius`. Only the edges are drawn:
as far in as `Slice` for a picture, or else the border, the bevel and the
corners.

Left out, it's a 3 px border in the color of the chosen row
(`Popup.Selected`'s `Background`), or in the popup's `Text` color if that row
is a picture or see-through. `BorderWidth = "0"` draws none, and so does
`CycleOutline = "no"` in the settings, but for screenshots.

### Menu — the root menu, the window menu and the rest

Menus are drawn by VisiWM: the root menu (right-click the desktop), the
window menu (right-click a titlebar, or the `Menu` button), the window list
(middle-click the desktop) and any menu in `menu.conf`.

**A theme with no Menu blocks still gets matching menus.** Each of `Menu`,
`Menu.Item` and `Menu.Selected` that the theme leaves out is drawn as its
`Popup`, `Popup.Item` or `Popup.Selected`, picture included. Once a theme
has the block, that part starts from the defaults below instead, and only
the keys you write change it.

A menu is a box (`Menu`) holding an optional title line (`Menu.Title`) and
its lines. A line is an item (`Menu.Item`, or `Menu.Selected` for the one
the pointer or the arrow keys are on) or a separator (`Menu.Separator`). A
separator with a label is a heading (`Menu.Heading`) instead, and a line that
only says something, such as "No iconified windows", is a note (`Menu.Note`).
A line that opens a submenu ends in `Arrow`; the choice in use, such as
the current theme in the Themes menu, ends in `Mark`.

| Block | Keys | Defaults |
|---|---|---|
| `Menu` | `Picture Slice Fill Background BorderColor BorderWidth Padding Font Arrow Mark Overlap Underline IconSize` | the popup's look, padding `1 4 1 4`, the popup's font, arrow `▸`, mark `✓`, overlap 1, underline yes, icon size 16 |
| `Menu.Item` (a line) | `Picture Slice Fill Background BorderColor BorderWidth Padding Text` | nothing drawn behind the line, padding `12 4 12 4`, the popup's text color |
| `Menu.Selected` (the chosen line) | `Picture Slice Fill Background BorderColor BorderWidth Text` | the popup's selected colors |
| `Menu.Title` | `Picture Slice Fill Background BorderColor BorderWidth Padding Font Text Close` | background `#ffffff14`, padding `12 4 12 4`, font `Sans Bold 10`, text `#b3b3b3`; `Close`, the mark that closes a pinned menu, `×` |
| `Menu.Title.Hover` (under the pointer) | `Picture Slice Fill Background BorderColor BorderWidth Text` | the title, unchanged |
| `Menu.Heading` | `Picture Slice Fill Background BorderColor BorderWidth Padding Font Text` | no box, the item's padding, the menu's font, `Menu.Separator`'s text |
| `Menu.Note` | `Picture Slice Fill Background BorderColor BorderWidth Padding Text` | no box, the item's padding and text, half as strong |
| `Menu.Separator` | `Picture Slice Fill Background BorderColor BorderWidth Padding Height Text` | nothing drawn, only a gap: 2 px high, padding `6 1 6 1`, text as the title's |

- `Arrow` and `Mark` are text, up to 32 bytes each, so any character in the menu font works
  (`›`, `→`, `»`).
- `Overlap` is how many pixels a submenu covers of the menu that opened it.
- `Underline = "no"` hides the line under each line's key letter. The key
  still works.
- `IconSize` is the side of the square each line's icon is drawn in, in
  pixels, up to 256. A picture of another shape is fitted inside, centered.
  When any line of a menu has an icon, every line makes room for one, with
  the item padding's left side as the gap before the text. A line is at
  least `IconSize` high. `IconSize = "0"` draws no icons.
- A separator with no label is only a gap: its box is `Height` high, sits
  inside `Padding`, and is empty. For something in it, give it a `Picture`
  or a `Background`; the start menu, the calendar, the status panels and the
  bar then have it too (the bar not a `Picture`). The size of the gap is
  `Height` and the top and bottom of `Padding`, 4 px in all if you say
  nothing. Set here, it holds for the start menu, the calendar and the status
  panels too, unless their own `Separator` says otherwise; the bar's gap is
  `Bar.Separator`'s `Width` and the sides of its `Padding`.

A menu too tall for the screen shows the lines that fit. The arrow keys and
the mouse wheel scroll it.

### Dialog — the search and command dialogs

`ShowSearchDialog` (Mod+F) and `ShowCmdDialog` (Mod+R) open a box near the
top of the screen: a title line (`Dialog.Title`), a line to type in
(`Dialog.Input`), and under it a list of rows: the windows that match, or
Tab's completions. A row is `Dialog.Item`, or `Dialog.Selected` for the one
Enter picks.

**A theme with no Dialog blocks still gets matching dialogs.** Each of
`Dialog`, `Dialog.Title`, `Dialog.Item` and `Dialog.Selected` that the theme
leaves out is drawn as its `Menu`, `Menu.Title`, `Menu.Item` or
`Menu.Selected`. `Dialog.Input` has no menu counterpart; left out, it is a
dark sunken box.

| Block | Keys | Defaults |
|---|---|---|
| `Dialog` | `Picture Slice Fill Background BorderColor BorderWidth Padding Font Width Spacing` | the menu's look, padding `10 6 10 6`, or the menu's on the sides where that is more, the menu's font, width 480 (100 to 4000; never wider than the screen), spacing 6 |
| `Dialog.Title` | `Picture Slice Fill Background BorderColor BorderWidth Padding Font Text` | nothing drawn behind it, padding `2 0 2 0`, font `Sans Bold 10`, the menu title's text color |
| `Dialog.Input` | `Picture Slice Fill Background BorderColor BorderWidth Padding Text Cursor` | background `#00000059`, border `#808080` 1 px, padding `6 4 6 4`, the popup's text color; `Cursor` is the text color unless given |
| `Dialog.Item` (a row) | `Picture Slice Fill Background BorderColor BorderWidth Padding Text` | nothing drawn behind the row, the menu item's padding and text color |
| `Dialog.Selected` (the chosen row) | `Picture Slice Fill Background BorderColor BorderWidth Text` | the menu's selected colors |

Ten rows show at once; the rest scroll with the arrow keys.

### Browser — the wallpaper browser

Browse... in the Wallpapers menu (`ShowWallpaperBrowser`) opens a box in the
middle of the screen. Its title and the line to type in are `Dialog.Title` and
`Dialog.Input`. Under them are the places to start from, beside the folder's
folders and pictures as tiles, and a line that says what is there, with a
button. Every block takes the usual look keys.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `Browser` | `Width` (860), `Height` (580; neither ever larger than the screen), `Padding`, `Spacing` (8), `Font` | `Dialog`, with a padding of at least 12 |
| `Browser.Place` | `Width` (150; 0: no places), `Padding`, `Text` | `Menu.Item` |
| `Browser.Item`, a folder or picture | `Width` and `Height` of its picture (160 and 96, or more to fill the box), `Spacing` between tiles (4), `Padding` (6), `Text` | `Menu.Item` |
| `Selected` in `Place` and `Item`: the folder shown, and the one Return takes | `Text` | `Menu.Selected` |
| `Browser.Folder`, the picture of a folder | | a plain folder in the `Item`'s `Text` color |
| `Browser.Note`, the line at the bottom | `Padding`, `Text` | no box, `Menu.Item`'s text, fainter |
| `Browser.Button` | `Padding`, `Text` | a thin line around it |
| `Browser.Scrollbar` | `Width` (0: none) | `StartMenu.Scrollbar` |
| `Browser.Scrollbar.Thumb` | | `StartMenu.Scrollbar.Thumb` |
| `Hover` in `Place`, `Place.Selected`, `Item`, `Item.Selected`, `Button` and `Scrollbar.Thumb` | `Text` (not in `Thumb`) | the block it is in, tinted |

The picture in use has the menus' `Mark` before its name.

### Overview — every window at once

Mod+Tab (`ToggleOverview`) covers the monitor with a box for each workspace,
the workspace's name at the top of it and its windows in it as live
thumbnails, frames and all, each with its title underneath. Workspaces without
windows get a small box in a row at the bottom. Every block takes the usual
look keys.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `Overview`, the backdrop | `Padding` (24), `Spacing` between the boxes (16), `Font` of the windows' titles, `Iconified` (50): how solid a hidden window is, in percent | black, 55% |
| `Overview.Workspace` | `Padding` | `Dialog`, with a padding of at least 10 and 8 |
| `Overview.Workspace.Hover`, the one a click or a dragged window goes to | | `Workspace`, tinted |
| `Overview.Title` | `Padding`, `Font`, `Text` | `Dialog.Title` |
| `Overview.Title.Current`, on the workspace shown | `Text` | `Menu.Selected` |
| `Overview.Window` | `Padding` (6), `Spacing` above the title (4), `Text` | no box, `Menu.Item`'s text |
| `Overview.Window.Selected`, under the pointer or picked with the keys | `Text` | `Menu.Selected` |

A backdrop you can see through is glass: `Blur` blurs what is behind it.

### Preview — a window over its systembar button

The pointer on a window's button in the systembar shows the window over it,
live, with its title on top.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `Preview` | `Width` and `Height`, the most the picture takes (240 and 160; `Width` 0: no previews), `Padding`, `Spacing` under the title (4), `Gap` to the button (6), `Font`, `Text` | `Popup`, with a padding of at least 6 |

### Variant — a different look for one kind of window

A window of one of these kinds is drawn with the main theme plus whatever its
Variant block changes:

| Kind | When it applies |
|---|---|
| `Urgent` | The window wants attention. |
| `Shaded` | The window is rolled up to its titlebar. |
| `Maximized` | The window is maximized. |
| `Borderless` | Only when a window rule sets `Variant = "Borderless"`. |
| `Dialog` | The window is a dialog. |
| `DropDown` | The window is a drop-down app. See below. |

When a window is several of these kinds at once, the first kind in that list
that the theme has a block for wins. A rule's `Variant` setting can also turn
on any of the other kinds.

Inside a variant block, the keys you give win and every other key comes from
the main theme. An **empty** block removes that part completely. For example,
`Variant Dialog { Buttons { Maximize { } } }` takes the Maximize button off
dialogs. `Variant { Dialog { ... } }` means the same as `Variant Dialog { ... }`.

```
Variant Maximized { Frame { Border = "0 26 0 0" } }      # no side edges
Variant Urgent    { Frame { Focused = "frame-urgent.png" } }
Variant Shaded    { Shadow { Radius = "4" } }
```

**Drop-down apps** come in from an edge of the screen. They use `Borderless`
as it is, so a theme with that block needs nothing more; a `DropDown` block is
laid over `Borderless` (or over the main theme without one) to change more:

```
Variant DropDown { Frame { Opacity = "92" }  Shadow { Radius = "24" } }
```

Draw it hanging from the top of the screen: a top border of 0, and the art at
the sides, bottom and bottom corners. VisiWM turns that picture round for the
other edges, and for one with a gap from its edge mirrors the bottom half to
close the top. It has no buttons, and only at the top edge a titlebar. A theme
with neither block gives drop-down apps its usual frame.

### Bar

The systembar, `visiwm-bar`, draws itself from the `Bar` blocks. It
holds a start button, the workspaces, a button for each window, the tray
(apps' own icons), the network, volume and battery icons and a clock, in
the order its own settings give (`bar.conf`). Each box takes the usual
look keys: a `Picture` with `Slice` and `Fill`, or a texture (`Background`,
`BorderColor` and the rest). A block the theme leaves out is drawn as
shown in the last column, so a theme with no `Bar` block still gets a bar
that matches its menus. A workspace's button shows its name, or just its
number if the user gave it none.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `Bar` | `Height` (0: fit the font), `Reserve` (what windows keep clear of; less than `Height` lets the art rise over the desktop), `Padding`, `Spacing`, `Font`, `Text` | `Popup` |
| `Bar.Start` | `Label` (default `Menu`; `""` for a picture alone), `Width` (0: fit the label), `Padding`, `Text` | `Menu.Item` |
| `Bar.Workspace` | `Padding`, `Text` | `Menu.Item` |
| `Bar.Task`, a window's button | `Width` (the most one takes), `IconSize` (0: 16, or less if the bar is lower), `Padding`, `Text` | `Menu.Item` |
| `Bar.Clock` | `Font`, `Padding`, `Text` | no box, the bar's `Text` |
| `Bar.Tray`, each app's icon | `IconSize` (0: 16, or less if the bar is lower), `Padding`, `Text` | no box, the bar's `Text` |
| `Bar.Status`, the network, volume and battery icons | `Icons`, `IconSize` (0: as `Bar.Tray`), `Padding`, `Text` | `Bar.Tray` |
| `Bar.Shortcut`, each pinned app's icon | `IconSize` (0: as `Bar.Tray`), `Padding`, `Text` | `Bar.Tray` |
| `Bar.Separator`, between the tray and the clock | `Width` (0: none), `Padding` | a gap 2 px wide, `Padding` `0 4 0 4`, beside the bar's own `Spacing`; in `Menu.Separator`'s colors if it has any; none if `Bar.Clock` has a box |
| `Bar.Workspace.Current`, `Bar.Task.Focused` | `Text` | `Menu.Selected` |
| `Bar.Start.Hover`, `Bar.Workspace.Hover`, `Bar.Workspace.Current.Hover`, `Bar.Task.Hover`, `Bar.Task.Focused.Hover`, `Bar.Clock.Hover`, `Bar.Tray.Hover`, `Bar.Status.Hover`, `Bar.Shortcut.Hover`: under the pointer | `Text` | the block it is in, tinted with its `Text` color |
| `Bar.Task.Iconified` | `Text` | `Bar.Task`, text half as strong |
| `Bar.Task.Iconified.Hover` | `Text` | `Bar.Task.Hover` |

So everything on the bar answers to the pointer, whatever the theme. For a
part that shouldn't, repeat its look in its `Hover` block.

The status icons come from the icon theme by their freedesktop names, such
as `audio-volume-medium-symbolic`, `network-wireless-signal-good-symbolic`
and `battery-level-50-charging-symbolic`. A symbolic icon is drawn in the
part's `Text` color, so it suits a dark bar or a light one. For pictures of
its own, a theme names a folder in it with `Icons` and puts PNGs or SVGs
there under those same names; they are drawn as they are, and any it leaves
out still come from the icon theme. The names it looks for, best first:

| Icon | Names |
|---|---|
| Volume | `audio-volume-muted-symbolic`, `-low-`, `-medium-`, `-high-` (up to a third, two thirds, more) |
| Network | `network-wired-symbolic`, `network-wireless-signal-none-symbolic`, `-weak-`, `-ok-`, `-good-`, `-excellent-`, `network-wireless-acquiring-symbolic`, `network-vpn-symbolic`, `network-offline-symbolic` |
| Battery | `battery-level-0-symbolic` to `battery-level-100-symbolic` in tens, each also `-charging-symbolic`, and `battery-level-100-charged-symbolic` when plugged in and full |
| Notifications | `notification-symbolic`, `notifications-symbolic`, `xsi-notifications-symbolic`, `preferences-system-notifications-symbolic`; with Do not disturb `notification-disabled-symbolic`, `notifications-disabled-symbolic`, `xsi-notifications-disabled-symbolic` |

A pinned app's icon is the app's own picture, or its first letter in `Text`
if there is none.

An app's tray icon is the app's own picture, drawn as it is, unless it is a
symbolic one, which is drawn in `Text` too. Its menu is a VisiWM menu,
drawn from the `Menu` blocks.

The user chooses what a window's button shows: its title, its app's icon, or
both. With only the icon it is as wide as `IconSize` and the `Padding` beside
it, in place of `Width`, so check that the button's art looks right that
narrow. The icon is the app's own picture. In a block whose `Text` is more
see-through than `Bar.Task`'s, such as `Bar.Task.Iconified`, the icon is
fainter by as much.

Blocks nest as everywhere else: `Bar { Task { Focused { ... } } }`.

```
Bar {
    Picture = "bar.png"   Slice = "8 4 8 4"
    Height  = "32"        Font  = "IBM Plex Mono 12px"   Text = "#7ee05c"
    Start   { Picture = "start.png"  Label = ""  Width = "40" }
    Task    { Picture = "pane.png"   Slice = "6 6 6 6"  Width = "220"
              Focused { Picture = "pane-lit.png"  Text = "#0b1408" } }
}
```

`visiwm-bar --preview bar.png THEME` draws the bar with made-up windows
into a PNG, to check a theme without logging in. It shows the window buttons
as `WindowButtons` in your `bar.conf` says.

### StartMenu

The systembar's start menu: a header line, a line to search in, the
categories beside the apps, and a row of buttons. Every block takes the usual
look keys. A block the theme leaves out is drawn as shown in the last
column, so a theme with no `StartMenu` block still gets one that matches its
menus. A `StartMenu`, `Calendar`, `StatusPanel` or `Notification` block that names no
`Picture` or `Background` keeps the menus', so you can change only its `Width`
or `Padding`. For no background at all, set `Background = "#00000000"`.

What it borrows from the menus is made roomier (a padding of at least 10
around it, and more in its parts unless your theme sets theirs) and, where
it is drawn in code with no `Radius`, gets round corners: 10 for the menu, 6
for its parts. If the buttons don't fit, they get less padding, then only
their icons.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `StartMenu` | `Width`, `Height` (both 540), `Gap` (from the bar), `Padding`, `Spacing` (8), `Font`, `Text`, `Icons` (see below) | `Menu` |
| `StartMenu.Header` | `Label` (default `VisiWM`; `""` for none), `Height` (0: fit the font), `Padding`, `Font`, `Text` | `Menu.Title`, without its box unless that is a `Picture` |
| `StartMenu.Search` | `Hint` (shown while it's empty), `HintText`, `Padding`, `Text`, `Cursor`, `IconSize` (16) | `Dialog.Input`, the hint half as strong |
| `StartMenu.Categories` | `Width` (150; 0: no categories), `Padding` | no box |
| `StartMenu.Category` | `Padding`, `Text`, `IconSize` (16; 0: no icons) | `Menu.Item` |
| `StartMenu.Apps` | `Columns` (1: a list; up to 16: a grid, the names under the icons), `Padding` | no box |
| `StartMenu.App` | `IconSize` (0: no icons), `Padding`, `Text` | `Menu.Item` |
| `StartMenu.Footer` | `Height` (0: fit the font), `Padding`, `Spacing` | no box |
| `StartMenu.Separator`, the gap above the buttons | `Height` (0: none), `Padding` | `Menu.Separator` |
| `StartMenu.Button` | `Padding`, `Text`, `IconSize` (16; 0: no icons) | `Menu.Item` |
| `StartMenu.Category.Selected`, `StartMenu.App.Selected`, `StartMenu.Button.Hover` | `Text` | `Menu.Selected` |
| `StartMenu.Category.Hover`, `StartMenu.App.Hover` | `Text` | the block it is in, tinted |
| `StartMenu.Category.Selected.Hover`, `StartMenu.App.Selected.Hover` | `Text` | their `Selected`, tinted with its `Text` color |
| `StartMenu.Scrollbar` | `Width` (0: none) | no box |
| `StartMenu.Scrollbar.Thumb` | | `StartMenu`'s `Text`, half as strong, with round ends |
| `StartMenu.Scrollbar.Thumb.Hover` | | the thumb, tinted |

```
StartMenu {
    Picture = "start-menu.png"   Slice = "40 8 8 8"
    Width   = "560"   Height = "520"   Gap = "4"   Padding = "44 10 10 10"
    Header     { Label = "" }
    Apps       { Columns = "4" }
    App        { IconSize = "48"   Padding = "6 6 6 6"
                 Selected { Picture = "pane-lit.png"   Slice = "6 6 6 6" } }
}
```

The icons beside the search, the categories and the buttons come from the
icon theme; one whose name ends in `-symbolic` is a plain shape, drawn in the
part's `Text`. `Icons = "icons"` names a folder in your theme to look in
first, for PNG or SVG files with the same names, drawn as they are:
`edit-find-symbolic`, `view-pin-symbolic` (Pinned), `view-app-grid-symbolic`
(All), `applications-internet-symbolic`, `-office-`, `-graphics-`,
`-multimedia-`, `-games-`, `-development-`, `-education-`, `-accessories-`,
`preferences-system-symbolic` (Settings), `applications-system-symbolic` and
`applications-other-symbolic`, and whatever `Icon` names in `bar.conf`. An app
with no icon gets `application-x-executable`.

The rows of apps are stretched by a few pixels where needed, so that the last
one in sight isn't cut.

### Calendar

What a click on the clock opens: the time and the date, a line, the month's
name between two buttons, the weekdays, and six weeks of days. The months of a
year and twelve years at a time are drawn with the `Day` blocks too. Every
block takes the usual look keys.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `Calendar` | `Width` (316), `Padding`, `Spacing` (4, above the weekdays), `Font`, `Text` | `Menu`, with a padding of at least 12 |
| `Calendar.Time` | `Padding`, `Font`, `Text` | no box, `Calendar`'s font at twice its size |
| `Calendar.Date`, a click on it goes to today | `Padding`, `Font`, `Text` | no box |
| `Calendar.Separator` | `Height` (0: none), `Padding` | `Menu.Separator` |
| `Calendar.Title`, the month's name | `Padding`, `Font`, `Text` | no box, `Menu.Title`'s font and text |
| `Calendar.Button` | `Padding`, `Text`, and the marks `Earlier` (`‹`), `Later` (`›`) | no box |
| `Calendar.Weekday` | `Padding`, `Text` | no box, `Menu.Separator`'s text |
| `Calendar.Week`, a week's number | `Padding`, `Text` | no box, fainter text |
| `Calendar.Day` | `Height` (0: fit the font), `Padding`, `Text` | no box |
| `Calendar.Day.Weekend` | `Text` | `Calendar.Day`, a little fainter |
| `Calendar.Day.Other`, in the month before or after | `Text` | `Calendar.Day`, much fainter |
| `Calendar.Day.Today` | `Text` | `Menu.Selected` |
| `Calendar.Day.Selected` | `Text` | `Calendar.Day` with a thin line around it |
| `Hover` in `Date`, `Title`, `Button`, `Day` and each kind of day | `Text` | the block it is in, tinted |

`visiwm-bar --preview-calendar calendar.png THEME` draws it into a PNG.

### StatusPanel

What a click on the volume, network or battery icon opens. All three are made
of the same parts: a title with a few words at its right, a slider with a
button beside it (the volume, and mute), lines to choose from (outputs and
networks), and a line to type a password in. The battery's charge is drawn as
the slider with no knob. Every block takes the usual look keys.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `StatusPanel` | `Width` (300), `Padding`, `Spacing` (2, between lines), `Font`, `Icons`, `IconSize` (16; 0: no icons) | `Menu`, with a padding of at least 10 and round corners |
| `StatusPanel.Title` | `Padding`, `Font`, `Text` | no box, `Menu.Title`'s font and text |
| `StatusPanel.Heading` | `Padding`, `Text` | no box, `Menu.Separator`'s text |
| `StatusPanel.Note`, a line that only says something | `Padding`, `Text` | no box, `Menu.Item`'s text, fainter |
| `StatusPanel.Separator`, a gap | `Height` (0: none), `Padding` | `Menu.Separator` |
| `StatusPanel.Item` | `Padding`, `Text` | `Menu.Item` |
| `StatusPanel.Item.Current`, the output or network in use | `Text` | `Menu.Selected` |
| `StatusPanel.Button`, the speaker that mutes, and a player's back, play and next | `Padding`, `Text` | no box |
| `StatusPanel.Track`, the slider's groove | `Height` (6) | `Menu.Item`'s text color, faint |
| `StatusPanel.Fill`, as much of it as is on | | `Menu.Selected`'s `Background`; the text color if that is a `Picture` or hardly shows |
| `StatusPanel.Fill.Muted` | | the text color, faint |
| `StatusPanel.Knob` | `Width`, `Height` (14; `Width` 0: none) | a disc in the text color |
| `StatusPanel.Input`, the password | `Padding`, `Text`, `Cursor` | `Dialog.Input` |
| `Hover` in `Item`, `Item.Current`, `Button`, `Track`, `Fill` and `Knob`: under the pointer, or chosen with the keys | `Text` | the block it is in, tinted |

A `Fill` is drawn along the whole groove and shown up to the knob, so a
`Picture` or a gradient in it is uncovered as the volume rises. `Icons` is a
folder of pictures as `Bar.Status`'s is, and is that one if left out; besides
those names the panels look for `audio-speakers-symbolic`,
`audio-headphones-symbolic`, `video-display-symbolic`,
`network-wireless-symbolic` and `preferences-system-symbolic`, and for a
player's buttons `media-skip-backward-symbolic`,
`media-playback-start-symbolic`, `media-playback-pause-symbolic` and
`media-skip-forward-symbolic`. The song beside them is in `Item`'s text.

`visiwm-bar --preview-volume volume.png THEME` draws one into a PNG, and so
do `--preview-network` and `--preview-battery`. The menus that a right click on
the icons opens are drawn from the `Menu` blocks.

### Notification

A notification that has popped up: a card with the app's picture or icon, its
name, a title, a few lines of text, up to four buttons and a mark that closes
it. Every block takes the usual look keys.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `Notification` | `Width` (360), `Padding`, `Spacing` (10, between the icon and the text), `Gap` (10, between two of them), `Margin` (12, from the screen's edges), `IconSize` (40; 0: none), `Font`, `Text` | `Menu`, with a padding of at least 12 and round corners |
| `Notification.Critical`, one that can't wait | `Text`, its title's color | `Notification` with a border in `Outline`'s color, unless it is a `Picture`; the title is half way to that color |
| `Notification.App`, the app's name | `Padding`, `Font`, `Text` | no box, fainter text |
| `Notification.Title` | `Padding`, `Font`, `Text` | no box, `Menu.Title`'s font |
| `Notification.Body` | `Padding`, `Text` | no box, a little fainter |
| `Notification.Button` | `Padding`, `Text` | a faint box in the text's color |
| `Notification.Close` | `Padding`, `Text`, and the mark `Label` (`×`) | no box |
| `Hover` in `Notification`, `Critical`, `Button` and `Close`: under the pointer | `Text` (in `Button` and `Close`) | the block it is in, tinted |

`visiwm-bar --preview-notification card.png THEME` draws one into a PNG.

### NotificationPanel

The list that a click on the bell opens: a title and a button that clears them
all, the Do not disturb switch, and a card for each notification. Its cards
take their texts, buttons and mark from `Notification`'s blocks.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `NotificationPanel` | `Width` (380), `Height` (560, at most), `Padding`, `Spacing` (6, between cards), `Font` | `StatusPanel` |
| `NotificationPanel.Title` | `Padding`, `Font`, `Text` | `StatusPanel.Title` |
| `NotificationPanel.Note`, "No notifications" | `Padding`, `Text` | `StatusPanel.Note` |
| `NotificationPanel.Item`, a card | `Padding`, `Text` | a faint box in the text's color |
| `NotificationPanel.Button`, Clear all | `Padding`, `Text` | `StatusPanel.Item` |
| `NotificationPanel.Switch`, Do not disturb | `Padding`, `Text` | `StatusPanel.Item` |
| `NotificationPanel.Switch.On` | `Text` | `StatusPanel.Item.Current` |
| `NotificationPanel.Scrollbar` | `Width` | `StartMenu.Scrollbar` |
| `NotificationPanel.Scrollbar.Thumb` | | `StartMenu.Scrollbar.Thumb` |
| `Hover` in `Item`, `Button`, `Switch`, `Switch.On` and `Scrollbar.Thumb`: under the pointer, or chosen with the keys | `Text` | the block it is in, tinted |

`visiwm-bar --preview-notifications list.png THEME` draws it into a PNG.

### BarPanel

The systembar's settings, opened from Configure... in the bar's right-click menu: a title, a line
for each thing on the bar with three buttons on it, a heading, and a line for
each that can be added. Below those, four more lines like them: what the
window buttons show and where notifications pop up, with `Later` as their mark; the bar's position, with `Earlier` or `Later` as the mark for the way it would go, and
Reset.

| Block | Keys besides the look | Left out: drawn as |
|---|---|---|
| `BarPanel` | `Width` (300), `Padding`, `Spacing` (before the last four lines), `Font` | `Menu` |
| `BarPanel.Title` | `Padding`, `Font`, `Text` | `Menu.Title` |
| `BarPanel.Heading` | `Padding`, `Text` | no box, `Menu.Separator`'s text |
| `BarPanel.Item` | `Padding`, `Text` | `Menu.Item` |
| `BarPanel.Item.Selected` | `Text` | `Menu.Selected` |
| `BarPanel.Item.Hover`, `BarPanel.Item.Selected.Hover` | `Text` | the block it is in, tinted |
| `BarPanel.Button` | `Padding`, `Text`, and the marks `Earlier` (`▴`), `Later` (`▾`), `Remove` (`×`), `Add` (`+`) | no box |
| `BarPanel.Button.Hover` | `Text` | `Menu.Selected` |

`visiwm-bar --preview-panel panel.png THEME` draws it into a PNG.

The glass of the bar, the start menu and the calendar is blurred by the `Blur` section, as
a menu's is. Fully opaque art shows nothing through, so it has no blur.
`visiwm-bar --preview-start menu.png THEME`
draws it, with the apps installed here, into a PNG.

---

## 4. Pictures: format, size, cutting, stretching

**File format.** Pictures must be PNG; no other format is read. They can be
RGBA or RGB, and a picture without alpha is made fully opaque. Cairo decodes
them, using libpng.

**Where they can come from.** A picture must be a file inside the theme's own
folder. A path that starts with `/` or contains `..` is refused with a
warning.

**Size.** With `ImageScale = "2"`, every picture is drawn at half its size in
pixels. Smoke's frame PNG is 144×184 pixels, so it's drawn 72×92 before it's
stretched. Draw your art at 2× and set `ImageScale = "2"` so it stays sharp
on high-density screens.

**Nine-slice cutting.** `Slice` gives four cut lines: left, top, right and
bottom, measured from the picture's edges in drawn (not raw) pixels.

```
 ┌────┬──────────────┬────┐
 │ TL │  top strip   │ TR │   corners: drawn as they are
 ├────┼──────────────┼────┤
 │ L  │   (middle,   │ R  │   strips: filled as `Fill` says
 │    │  not drawn)  │    │
 ├────┼──────────────┼────┤
 │ BL │ bottom strip │ BR │
 └────┴──────────────┴────┘
```

- The corners never change size or shape.
- Each strip fills its length, stretched or tiled according to `Fill`. Use
  `Tile` for anything with a repeating pattern, such as rivets, pinstripes or
  hull panel seams, so it repeats instead of smearing. Use `Center` for an
  ornament that belongs in the middle of an edge, such as a notch or a badge:
  it keeps its size, and the strip's first and last line of pixels stretch over
  the rest. `Grow` is for one that should be longer on a longer edge, with ends
  that never change shape: the strip is cut in half, and the spare room is
  shared equally between the two sides and the middle, where the strip's middle
  line of pixels stretches. So draw it short, and plain in the middle: one that
  is 100 wide is about 200 in a 400 wide window and 600 in a 1600 wide one.
  For both, keep the left and right (or top and bottom) slices equal, since
  the middle is the strip's own.
- The middle piece stretches to fill what's left. In a frame, the app's window
  covers most of it. In a popup, it's the popup's background.
- If the box is smaller than its corners, the corners shrink to fit.
- If a pair of slices adds up to more than the picture (for example
  left + right is wider than the picture), the loader warns and cuts the
  picture in half instead.

**Click-through artwork.** `ClickThrough = "45"` means any frame pixel less
than 45% opaque lets clicks pass through to the window or desktop below. With
`0`, only fully clear pixels let clicks through. Use it for painted shadows,
glows and ornaments that stick out, so they don't catch clicks meant for
something else. The titlebar's drag area still moves the window even where the
art there is see-through.

**Shadows.** There are two ways to get one:

1. **Paint it into the frame PNG.** Leave empty room around the frame (Smoke
   leaves `16 14 16 20`). Include that room in `Border`, mark the frame's real
   edges with `Resize Sides`, and set a `ClickThrough` value so the shadow
   doesn't take clicks.
2. **Let VisiWM draw it** with the `Shadow` section. It's drawn in code,
   takes no clicks, and is hidden when a window is maximized or fullscreen.

---

## 5. Color, transparency, fonts and blur: a checklist

What a theme can use **today**:

| Feature | Status | How |
|---|---|---|
| **Transparency** | Works today | The frame, titlebar, button and popup pictures keep their alpha, and the desktop or windows behind show through. Popup and Lock colors take `#rrggbbaa`, but Lock colors are always forced opaque. |
| **Split material** (opaque gunmetal and glass in one frame) | Works today, painted | Paint both in the same frame PNG: the gunmetal panels fully opaque, the smoked green plexiglass at about 60–85% opacity. Nine-slicing keeps both. Tile the strips if the hull texture repeats. |
| **Pinstripe along the seam** | Works today, painted | Paint it on the frame PNG where the two materials meet. Set that strip's `Fill` to `Tile`, or keep the stripe along the strip's length so stretching doesn't blur it. |
| **LED-gradient glass borders** (brightest near the light source) | Works today, painted and fixed | Paint the gradient into the PNG. Corners keep it exactly. A stretched strip stretches the gradient along its length, so a gradient *across* the edge stays crisp. The light can't move or react to anything; it's fixed in the art. |
| **Different look when focused, unfocused or urgent** | Works today | `Focused`, `Unfocused` and `Attention` pictures, plus the `Urgent` variant. |
| **Title text glow or engraving** | Works today | `Title Shadow = "#00ff8860 0 0"` draws a colored copy underneath. For a soft glow, draw the glow into the titlebar art instead. |
| **Drop shadow** | Works today | §4. |
| **Fonts** | Works today | Any font Pango can find, in the Pango text form (`"Family, Fallback Bold 13px"`). The title, popups, menus, dialogs and the bar have text. |
| **Blur behind the glass** | Works today | The `Blur` section in §3. The glass blurs whatever is behind it, windows included. Where live blur can't run it blurs only the wallpaper, with the theme's `Frost` over windows (Stitch, Dec 27: never wallpaper showing through). |
| **Texture parts** (solid colors, gradients, bevels and borders drawn in code, with no PNG) | Works today | See Textures in §3. A frame, titlebar, popup, menu or dialog can be drawn with no PNG at all. |
| **Menus** (the root menu, the window menu, the menu behind the `Menu` button) | Works today | The `Menu` blocks, or the popup's look if the theme has none. Icons on menu lines, sized by `IconSize`. |
| **Search and command dialogs** | Works today | The `Dialog` blocks, or the menu's look if the theme has none. |
| **Systembar** | Works today | The `Bar` blocks in §3: start button, workspaces, window buttons and clock. The start menu has its own `StartMenu` blocks. |
| **Theme wallpaper** | Works today | The `Wallpaper` section in §3. Picking a theme brings its wallpaper; one written in visiwm.conf wins over it. |

**A practical recipe: gunmetal and green glass.** Draw one 2× frame PNG with:

- the gunmetal hull on the top bar and the corners;
- smoked green glass at about 75% opacity down the sides and bottom;
- a 1-pixel bright pinstripe where the two materials meet;
- an LED gradient on the outer edge of the glass.

Set `Fill = "Tile Tile Tile Tile"` if the hull texture repeats. Draw the
buttons as 2× PNGs, giving each its six states and its toggled states. Put
`Popup.Picture` on a smaller cut of the same materials, so the Alt-Tab list
and the workspace popup match the frames.

`tests/themes/smoke/make-art.py` is a working example of drawing all the art from a
script with Pillow, so every size stays in step with `theme.conf`.

---

## 6. Worked example: Smoke, annotated

Smoke is a small theme that the tests use; it isn't installed. This is
`tests/themes/smoke/theme.conf` as it is today, with notes added (lines
starting `#>`). The real file has none of these notes.

```
Theme {
    Name   = "Smoke"
    Format = "1"        #> uses only format-1 keys; "2" would load the same
}

Frame {
    Focused    = "frame-focused.png"   #> 144x184 px RGBA, so 72x92 at ImageScale 2
    Unfocused  = "frame-unfocused.png" #> lighter, fainter glass
    ImageScale = "2"                   #> every picture is 2x art

    # These include the empty room for the shadow: 16 14 16 20.
    Border = "20 42 20 24"   #> frame thickness. Left: 16 shadow + 4 glass.
                             #> Top: 14 shadow + 28 titlebar.
    Slice  = "32 48 32 36"   #> corners bigger than Border, so the rounded
                             #> corners and the shadow's soft corners
                             #> don't stretch

    MinimumSize  = "160 60"
    ClickThrough = "45"      #> the painted shadow is under 45% opaque,
                             #> so clicks pass through it
                             #> (no Fill: plain gradients stretch well)
}

Titlebar {                   #> drag area: glass only, no shadow room
    Left   = "20"            #> = Border left
    Right  = "20"
    Top    = "14"            #> just below the shadow room
    Height = "28"            #> 14 + 28 = 42 = Border top
                             #> (no picture: the titlebar is in the frame art)
}

Title {
    Left   = "48"            #> leaves room for the Close button at 24..40
    Right  = "32"
    Middle = "28"            #> 14 + 28/2: the middle of the titlebar
    Align  = "Left"
    Font   = "Noto Sans, Ubuntu, DejaVu Sans, Sans Bold 13px"
                             #> fallbacks first, then style and size
    Focused   = "#eceef1"
    Unfocused = "#b0b4bb"
                             #> no Shadow: flat text
}

Buttons {                    #> only Close: no Maximize, Minimize, etc. are shown
    Close {
        Left = "24"          #> measured from the frame's left edge (shadow included)
        Top  = "20"          #> centered in the titlebar: 14 + (28-16)/2
        Size = "16 16"       #> drawn size; the PNGs are 32x32 (2x)
        Normal    = "close-normal.png"
        Unfocused = "close-unfocused.png"
        Hover     = "close-hover.png"
        Pressed   = "close-pressed.png"
                             #> UnfocusedHover/Pressed fall back to Hover/Pressed
    }
}

Resize {
    Sides   = "16 14 16 20"  #> the glass edge = just inside the shadow room
    Outside = "5 5 5 5"      #> grab up to 5 px outside it (in the shadow)
    Inside  = "4 4 4 4"      #> and 4 px inside it
    Corner  = "16"
}

#> Left out, so these take their defaults: Shadow (none drawn: it's painted),
#> Lock (black, the wallpaper blurred), Popup (built-in gray), Variant (none).
```

---

## 7. Mistakes: what happens and where to look

The theme parser treats every theme as possibly hostile, as the hardening
plan (§19 of the feature plan) asks. A broken or malicious theme can't crash
VisiWM or leave you without frames.

**What the loader does with each kind of mistake:**

| Mistake | What happens |
|---|---|
| Unknown section, key, button or variant | Warning, and the entry is skipped. A misspelled key shows up this way. |
| Bad number, color, font or word | Warning naming the key and the value it expected, then the default is used. |
| Picture missing, not a PNG, or outside the theme folder | Warning, then the fallback picture (see the tables in §3). |
| No usable `Frame Focused` picture | Warning, then the plain built-in frame, buttons and layout. The theme's colors, fonts, Lock and Popup settings still apply. |
| Slice bigger than its picture | Warning, then the picture is cut in half. |
| A size over its limit (see below) | Warning, then the limit is used. |
| `Font` size over 200 | Warning, then the default font is used. |
| A value over 4096 characters | Cut short, with a warning. |
| Sections nested more than 8 deep, or a section name over 256 characters | That section is ignored, with a warning. |
| `INCLUDE` nested more than 16 deep | Skipped, with a warning. |
| `INCLUDE` of something that isn't a regular file, or is over 1 MB | Skipped, with a warning. |
| `theme.conf` isn't a regular file, or is over 1 MB | Warning, then the built-in theme. |
| Templates and `INCLUDE`s that add up to about 20,000 entries or 16 MB | Reading stops there, with a warning. What came before is kept. |
| No theme with that name, or a bad name | Warning, then the built-in theme. |

**Where the messages go.** Every message is logged at error level in the form
`file:line: message`, for example:

```
/home/stitch/.config/visiwm/themes/mytheme/theme.conf:23: Title Align: expected Left, Center or Right, got "Middle"; skipped
```

VisiWM writes its log to standard error:

- **Started from the login screen:** LightDM sends the session's output to
  `~/.xsession-errors`. At the next login that file is renamed
  `~/.xsession-errors.old`, so after going back to Cinnamon, the VisiWM
  session's log is in the `.old` file.
- **Started nested in a window, or from a console:** the messages appear in
  the terminal you started it from.
- **On reload:** `visiwm-ctl reload` prints how many mistakes there were,
  and the details go to the same log.

For quick checking while you work, run a nested copy of VisiWM from a
terminal inside Cinnamon, and watch its output as you edit and reload.

**Size limits.** Sizes are capped so that a slip such as an extra zero can't
leave windows with no room, or need gigabytes to draw. In logical pixels:

| What | At most |
|---|---|
| `Border`, `Padding`, `BorderWidth`, `Spacing`, `Gap`, `Overlap`, `Height`, `Top`, `Middle`, button and cell `Size`, and the `Resize` keys | 256 (`Bar Height`: 512) |
| `Left`, `Right`, `MinimumSize`, `Reserve`, and the `Width` of bar items | 1000 |
| `Slice` | 4096, as for pictures |

Keys with a limit of their own, such as `BevelWidth`, give it in §3.

**Picture size limit.** A picture may be at most 4096 pixels wide and 4096
high. The loader reads the size from the PNG header before decoding, and
skips a bigger picture with a warning such as `"bg.png" is 8000x600;
pictures may be at most 4096x4096; skipped`.

---

## 8. First run: what Super does

A tap of **Super** (pressed and let go with no other key or button in
between) opens the root menu, the way Cinnamon's Super opens its menu; a second tap closes it. Super
in a combination, such as `Mod+Return` for a terminal, works as before. The
installed `/usr/local/share/visiwm/visiwm.conf` binds the tap like
this:

```
Keys {
    Super_L = "ShowMenu Root"
    Super_R = "ShowMenu Root"
}
```

Any modifier key can be bound on its own this way, such as `Alt_R`, to any
action. To switch the tap off, bind it to nothing in
`~/.config/visiwm/visiwm.conf`: `Super_L = ""`.

Right-clicking the desktop also opens the root menu. Its contents come from
`menu.conf`; copy `/usr/local/share/visiwm/menu.conf` to
`~/.config/visiwm/menu.conf` to change them.

When VisiWM runs in a window inside another desktop, that desktop may
catch Super first.

For a searchable app launcher as well, install one such as fuzzel
(`sudo apt install fuzzel`) and add `Mod+D = "Execute fuzzel"` to `Keys { }`.
