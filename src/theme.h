// SPDX-License-Identifier: GPL-2.0-or-later
/* A theme: theme.conf and its pictures, loaded into one object.
 *
 * theme_load always returns a complete theme. Anything missing or broken is
 * reported through the warn callback and replaced: a missing frame picture
 * means the plain built-in frame, a missing button picture means a plain
 * drawn one. Nothing here knows about wlroots, so it can be tested alone.
 *
 * All sizes are logical pixels (pixels on a normal screen). Pictures are
 * Cairo image surfaces, ImageScale times bigger than they are drawn.
 */
#ifndef VISIWM_THEME_H
#define VISIWM_THEME_H

#include <stdbool.h>
#include <cairo.h>
#include "conf.h"

/* Four numbers: left top right bottom. */
struct theme_box {
	int left, top, right, bottom;
};

struct theme_color {
	double r, g, b, a;
};

/* A terminal's colors: its own, then the 16 that programs choose from. */
enum theme_terminal_color {
	THEME_TERMINAL_BACKGROUND, /* the only one that may be see-through */
	THEME_TERMINAL_TEXT,
	THEME_TERMINAL_CURSOR,
	THEME_TERMINAL_CURSOR_TEXT,
	THEME_TERMINAL_SELECTION,
	THEME_TERMINAL_SELECTION_TEXT,
	THEME_TERMINAL_BLACK, /* then red, green, yellow, blue, magenta, cyan
	                       * and white, and the same eight, bright */
	THEME_TERMINAL_COLORS = THEME_TERMINAL_BLACK + 16,
};

enum theme_align {
	THEME_ALIGN_LEFT,
	THEME_ALIGN_CENTER,
	THEME_ALIGN_RIGHT,
};

/* A button's pictures, in the order of a strip: focused normal, hover,
 * pressed, then the same unfocused; then all six again for the toggled
 * look (maximized, shaded, sticky, above). */
enum theme_button_state {
	THEME_BUTTON_NORMAL,
	THEME_BUTTON_HOVER,
	THEME_BUTTON_PRESSED,
	THEME_BUTTON_UNFOCUSED,
	THEME_BUTTON_UNFOCUSED_HOVER,
	THEME_BUTTON_UNFOCUSED_PRESSED,
	THEME_BUTTON_TOGGLED,
	THEME_BUTTON_STATES = 2 * THEME_BUTTON_TOGGLED,
};

/* The state for a button that is so. */
static inline enum theme_button_state theme_button_state(bool focused,
		bool hover, bool pressed, bool toggled) {
	return (toggled ? THEME_BUTTON_TOGGLED : 0) +
		(focused ? 0 : THEME_BUTTON_UNFOCUSED) +
		(pressed ? THEME_BUTTON_PRESSED : hover ? THEME_BUTTON_HOVER : 0);
}

enum theme_button_kind {
	THEME_BUTTON_CLOSE,
	THEME_BUTTON_MAXIMIZE,
	THEME_BUTTON_MINIMIZE,  /* iconify */
	THEME_BUTTON_SHADE,
	THEME_BUTTON_MENU,      /* the window menu */
	THEME_BUTTON_STICKY,    /* on every workspace */
	THEME_BUTTON_ABOVE,     /* always on top */
	THEME_BUTTON_KINDS,
};

/* The button's section name, such as "Maximize" for Buttons.Maximize. */
const char *theme_button_name(enum theme_button_kind kind);

/* How a strip between two corners fills its length. */
/* How a wallpaper meets its monitor: Fill covers it and crops, keeping the
 * focus point in view; Fit shows all of it with the color round it;
 * Stretch ignores the shape; Tile repeats it; Center shows it at its own
 * size. */
enum theme_wallpaper_mode {
	THEME_WALLPAPER_FILL,
	THEME_WALLPAPER_FIT,
	THEME_WALLPAPER_STRETCH,
	THEME_WALLPAPER_TILE,
	THEME_WALLPAPER_CENTER,
	THEME_WALLPAPER_MODES,
};

enum theme_fill {
	THEME_FILL_STRETCH,
	THEME_FILL_TILE,
	THEME_FILL_CENTER,   /* at its own size in the middle */
	THEME_FILL_GROW,     /* in the middle, longer in a longer strip */
};

/* How a code-drawn box blends Background into BackgroundTo. The first
 * four go from Background on one side to BackgroundTo on the other; the
 * rest have Background at the edges and BackgroundTo in the middle. */
enum theme_gradient {
	THEME_GRADIENT_NONE,          /* Background only */
	THEME_GRADIENT_HORIZONTAL,    /* left to right */
	THEME_GRADIENT_VERTICAL,      /* top to bottom */
	THEME_GRADIENT_DIAGONAL,      /* top left to bottom right */
	THEME_GRADIENT_CROSS_DIAGONAL,/* top right to bottom left */
	THEME_GRADIENT_MIRROR_HORIZONTAL, /* left and right edges to the middle */
	THEME_GRADIENT_MIRROR_VERTICAL,   /* top and bottom edges to the middle */
	THEME_GRADIENT_RECTANGLE,     /* all four edges to the middle */
	THEME_GRADIENT_RADIAL,        /* the corners to the middle, round */
};

enum theme_bevel {
	THEME_BEVEL_NONE,
	THEME_BEVEL_RAISED,   /* light top and left, dark bottom and right */
	THEME_BEVEL_SUNKEN,   /* the other way round */
};

/* A box: nine-slice from a picture if it has one, else drawn in code (a
 * texture): Background blended into BackgroundTo by Gradient, inside a
 * BorderWidth frame of BorderColor, with a BevelWidth bevel just inside
 * the border. */
struct theme_look {
	cairo_surface_t *picture;   /* may be NULL */
	struct theme_box slice;
	enum theme_fill fill[4];
	struct theme_color background, background_to, border_color;
	int border_width;
	enum theme_gradient gradient;
	enum theme_bevel bevel;
	int bevel_width;
	struct theme_color bevel_light, bevel_dark;
	/* The corners of a code-drawn box; pictures have their own. Not set: a
	 * tint over an open box is rounded all the same (draw_item). */
	int radius;
	bool radius_set;
};

/* A nine-slice picture: corners keep their shape, the strips stretch,
 * tile, center or grow. Or, if textured, a code-drawn look for each state instead, which
 * fills the whole area. */
struct theme_picture {
	/* unfocused and attention may equal focused */
	cairo_surface_t *focused, *unfocused, *attention;
	struct theme_box slice;
	enum theme_fill fill[4];  /* left top right bottom strips */
	bool textured;
	struct theme_look texture[3];  /* focused, unfocused, attention */
};

/* A row in a popup's list: its box and its text color. */
struct theme_item {
	struct theme_look look;
	struct theme_color text;
};

/* A button or label on the bar: its box, the room around its text, and
 * the text's color. */
struct theme_bar_item {
	struct theme_look look;
	struct theme_box padding;
	struct theme_color text;
	bool tint;  /* a Hover the theme left out: look, tinted with text */
};

struct theme_button {
	bool shown;
	bool from_right;  /* x is measured from the frame's right edge */
	int x, y, width, height;
	cairo_surface_t *image[THEME_BUTTON_STATES]; /* never NULL when shown */
};

/* Kinds of window that a theme can draw differently, with a Variant
 * block. Order matters: when several apply, the first one the theme has
 * wins (see theme_pick). */
enum theme_variant {
	THEME_VARIANT_URGENT,
	THEME_VARIANT_SHADED,
	THEME_VARIANT_MAXIMIZED,
	THEME_VARIANT_BORDERLESS,
	THEME_VARIANT_DIALOG,
	THEME_VARIANT_DROPDOWN, /* laid over Borderless too, if there is one */
	THEME_VARIANTS
};

struct theme {
	char *name;
	/* The main theme with each Variant block laid over it, or NULL if the
	 * theme has no such block. Variants have no variants. */
	struct theme *variants[THEME_VARIANTS];
	double image_scale;

	struct theme_picture frame;   /* always present */
	struct theme_box border;      /* where the window sits inside the frame */
	int min_width, min_height;
	int click_through;            /* percent */
	int opacity[2];               /* the window's, focused and not, percent */

	struct {
		int left, right, top, height;
		bool fit_title;           /* Width = "Title" */
		struct theme_picture picture; /* optional: focused may be NULL */
	} titlebar;

	struct {
		int left, right, middle;
		enum theme_align align;
		char *font;
		struct theme_color focused, unfocused, attention;
		/* Drawn first, offset, under the text; alpha 0 for none. */
		struct theme_color shadow;
		int shadow_x, shadow_y;
	} title;

	/* A soft shadow around the frame, Radius wide; 0 for none. It takes
	 * no clicks. */
	struct {
		int radius;
		struct theme_color color;
		int x, y;                 /* offset */
	} shadow;

	/* Blur behind the glass: where a picture is neither clear nor
	 * opaque. Over the desktop, a blurred copy of the wallpaper Radius
	 * logical pixels wide; over a window, Frost (alpha 0 for none), never
	 * the wallpaper. Radius 0: no blur. Pixels fainter than Glass percent
	 * (a painted shadow) are not glass. */
	struct {
		int radius;
		struct theme_color frost;
		int glass;                /* percent opaque from which it is glass */
	} blur;

	/* What covers the screens while the session is locked, under the lock
	 * screen's own surfaces: Color, and Abandoned once the locker has
	 * died without unlocking. Always opaque. */
	struct {
		struct theme_color color, abandoned;
		/* Over Color while a locker lives: the wallpaper, blurred by blur
		 * logical pixels (0: sharp), and shade over it. */
		bool wallpaper;
		int blur;
		struct theme_color shade;
		/* swaylock's ring: see lock_describe. */
		char *font;
		int radius, thickness;
		struct theme_color fill, ring, text, key, erase, wrong;
	} lock;

	/* Each shown only if the theme has its block. */
	struct theme_button buttons[THEME_BUTTON_KINDS];

	struct {
		struct theme_box sides, outside, inside;
		int corner;
	} resize;

	/* Popups: the keys typed in a key chain, the workspace popup and the
	 * NextWindow list. The box holds an optional title line, an optional
	 * list of rows and an optional grid of workspace cells, Spacing
	 * apart. */
	struct {
		struct theme_look look;
		struct theme_box padding;   /* room around what is inside */
		char *font;
		struct theme_color text;
		int spacing;
		struct theme_box item_padding;  /* room around each row's text */
		struct theme_item item, selected;
		int icon_size;                  /* a window's icon; 0: none */
		int cell_width, cell_height, cell_gap;
		struct theme_look cell, current_cell;
	} popup;

	/* Round the window NextWindow has picked; only its edges show. */
	struct theme_look outline;

	/* Menus. A theme with no Menu, Menu.Item or Menu.Selected block draws
	 * that part as its Popup, Popup.Item or Popup.Selected. */
	struct {
		struct theme_look look;
		struct theme_box padding;   /* room around the rows */
		char *font;
		char *arrow;                /* after a submenu's label */
		char *mark;                 /* after the current choice's */
		int overlap;                /* a submenu over its parent's edge */
		bool underline;             /* underline the letter that picks */
		int icon_size;              /* a line's icon, square; 0: none */
		struct theme_box item_padding;
		struct theme_item item, selected;
		/* The menu's title, and a separator with a label. */
		struct theme_item title;
		struct theme_bar_item title_hover; /* under the pointer */
		struct theme_box title_padding;
		char *title_font;
		char *close;                /* what closes a pinned menu */
		/* A separator: a box Height high, with Padding around it. Only a
		 * gap unless the theme draws something in it. Text is the color
		 * of headings that have none of their own. */
		struct theme_item separator;
		struct theme_box separator_padding;
		int separator_height;
		/* A separator's label, and a line that only says something, such as
		 * "No windows". Left out, both are words with no box. */
		struct theme_bar_item heading, note;
		char *heading_font;
	} menu;

	/* The search and command dialogs: a box (Dialog) with a title line,
	 * a line to type in (Dialog.Input) and a list of rows under it, Spacing
	 * apart. Each of Dialog, Dialog.Title, Dialog.Item and Dialog.Selected
	 * that a theme leaves out is drawn as its Menu counterpart. */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font;
		int width, spacing;
		struct theme_item title;
		struct theme_box title_padding;
		char *title_font;
		struct theme_item input;
		struct theme_box input_padding;
		struct theme_color cursor;
		struct theme_box item_padding;
		struct theme_item item, selected;
	} dialog;

	/* The systembar, drawn by visiwm-bar: a box (Bar) holding the
	 * start button, the workspaces, a button for each window and the
	 * clock, Spacing apart. A part the theme leaves out is drawn as its
	 * Popup (the bar) or Menu.Item counterpart; Current and Focused left
	 * out as Menu.Selected; Iconified as Task with fainter text. A Hover
	 * left out is the look it stands for, tinted; Iconified's is Task's. */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font, *clock_font;
		struct theme_color text;
		int height;               /* 0: fit the font */
		int reserve;              /* kept clear of windows; -1: Height */
		int spacing;
		char *start_label;
		int start_width;          /* 0: fit the label */
		int task_width;           /* the most one window's button takes */
		int task_icon_size;       /* its app's icon; 0: fit the bar */
		struct theme_bar_item start, start_hover;
		struct theme_bar_item workspace, workspace_current, workspace_hover;
		struct theme_bar_item workspace_current_hover;
		struct theme_bar_item task, task_focused, task_iconified, task_hover;
		struct theme_bar_item task_focused_hover, task_iconified_hover;
		struct theme_bar_item clock, clock_hover;
		/* The tray's icons, apps' own, IconSize square (0: fit the bar);
		 * and the bar's own status icons (volume, network, battery), with
		 * their pictures from Icons, a folder in the theme (or NULL: the
		 * icon theme's). A symbolic icon is drawn in Text. */
		struct theme_bar_item tray, tray_hover;
		int tray_icon_size;
		struct theme_bar_item status, status_hover;
		/* Apps that start with a click, IconSize square (0: fit the bar). */
		struct theme_bar_item shortcut, shortcut_hover;
		int shortcut_icon_size;
		int status_icon_size;
		char *status_icons;
		/* Between the tray and the clock, upright. */
		struct theme_look separator;
		struct theme_box separator_padding;
		int separator_width;      /* 0: none */
	} bar;

	/* The wallpaper browser: a box (Browser) with Dialog's title and line to
	 * type in, then the places to start from (Place) beside the folder's
	 * folders and pictures (Item), a line that says what is there (Note) and
	 * a Button. A Selected is where the keys are. A part left out is drawn
	 * as Dialog, as its Menu counterpart, or as the start menu's Scrollbar;
	 * a Hover, as the look it stands for, tinted. */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font;
		int width, height, spacing;
		int places_width;
		struct theme_bar_item place, place_hover;
		struct theme_bar_item place_selected, place_selected_hover;
		struct theme_bar_item item, item_hover;
		struct theme_bar_item item_selected, item_selected_hover;
		int picture_width, picture_height, item_spacing;
		struct theme_look folder;
		bool has_folder;          /* else a plain one in the text's color */
		struct theme_bar_item note, button, button_hover;
		struct theme_look scrollbar;
		struct theme_bar_item thumb, thumb_hover;
		bool thumb_round;
		int scrollbar_width;      /* 0: none */
	} browser;

	/* The overview: a backdrop over the monitor (Overview), a box for each
	 * workspace (Workspace) with its name (Title), and in it its windows
	 * (Window), each with its title under it; Selected is where the pointer
	 * or the keys are. A part left out is drawn as its counterpart in Dialog
	 * or Menu. */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font, *title_font;
		int spacing, label_gap;
		int iconified;            /* how solid a hidden window is, percent */
		struct theme_bar_item workspace, workspace_hover;
		struct theme_bar_item title, title_current;
		struct theme_bar_item window, window_selected;
	} overview;

	/* The window shown over its button in the systembar. A part left out is
	 * drawn as Popup. */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font;
		struct theme_color text;
		int width, height;        /* the most it takes; width 0: none */
		int spacing, gap;
	} preview;

	/* The systembar's start menu: a box (StartMenu) with a header line, a
	 * line to search in, the categories beside the apps, and a row of
	 * buttons (Footer), Spacing apart. A part left out is drawn as its Menu
	 * counterpart, Search as Dialog.Input; the boxes that only hold others
	 * (Categories, Apps, Footer) then have no look. A Hover left out is the
	 * look it stands for, tinted; but Button's is drawn as Menu.Selected, as
	 * it is the keys' choice too. Icons is a folder in the theme (or NULL:
	 * the icon theme's) with pictures for the categories, the buttons and
	 * the search. */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font;
		struct theme_color text;
		int width, height, spacing;
		int gap;                  /* between it and the bar */
		char *icons;
		int search_icon_size, category_icon_size, button_icon_size;
		struct theme_look separator;  /* above the buttons */
		struct theme_box separator_padding;
		int separator_height;     /* 0: none */
		struct theme_bar_item header;
		char *header_label, *header_font;
		int header_height;        /* 0: fit the font */
		struct theme_bar_item search;
		char *search_hint;
		struct theme_color search_hint_text, search_cursor;
		struct theme_bar_item categories, apps, footer;
		int categories_width;
		int columns;              /* 1: a list; more: a grid */
		int footer_height, footer_spacing;
		struct theme_bar_item category, category_selected, category_hover;
		struct theme_bar_item category_selected_hover;
		struct theme_bar_item app, app_selected, app_hover;
		struct theme_bar_item app_selected_hover;
		int icon_size;            /* 0: none */
		struct theme_bar_item button, button_hover;
		struct theme_look scrollbar;
		struct theme_bar_item thumb, thumb_hover; /* text: only the tint */
		bool thumb_round;         /* left out, so drawn with round ends */
		int scrollbar_width;
	} start_menu;

	/* The calendar the bar's clock opens: a box (Calendar) with the time and
	 * the date, a line, the month's name between two buttons, the names of
	 * the weekdays, and the days. A Hover left out is the look it stands
	 * for, tinted. */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font, *time_font, *date_font, *title_font;
		bool time_large;          /* time_font isn't Time's own: double it */
		struct theme_color text;
		int width, spacing;
		struct theme_bar_item time, date, date_hover, title, title_hover;
		struct theme_bar_item button, button_hover;
		char *earlier, *later;    /* the marks on the buttons */
		struct theme_look separator;
		struct theme_box separator_padding;
		int separator_height;     /* 0: none */
		struct theme_bar_item weekday, week;  /* week: its number */
		struct theme_bar_item day, day_hover, weekend, weekend_hover;
		struct theme_bar_item other, other_hover; /* the months beside */
		struct theme_bar_item today, today_hover, selected, selected_hover;
		int day_height;           /* 0: fit the font */
	} calendar;

	/* What a click on the volume, network or battery icon opens
	 * (StatusPanel): a title, a slider with a button beside it, headings,
	 * lines to choose from, a line to type a password in, and a gauge that
	 * is drawn as the slider without its Knob. A part left out is drawn as
	 * its Menu counterpart, Input as Dialog.Input. Hover is the keys' choice
	 * too. Icons is a folder in the theme (or NULL: Bar.Status's). */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font, *title_font;
		int width, spacing;
		char *icons;
		int icon_size;
		struct theme_look separator;
		struct theme_box separator_padding;
		int separator_height;     /* 0: none */
		struct theme_bar_item title, heading, note;
		struct theme_bar_item item, item_hover;
		struct theme_bar_item current, current_hover; /* the one in use */
		struct theme_bar_item button, button_hover;
		struct theme_bar_item input;
		struct theme_color cursor;
		struct theme_bar_item track, track_hover;     /* text: the tint */
		struct theme_bar_item fill, fill_hover, fill_muted;
		struct theme_bar_item knob, knob_hover;
		int track_height, knob_width, knob_height;
	} status_panel;

	/* A notification that pops up (Notification): a card with a picture, the
	 * app's name, a title, a text, buttons, and one to dismiss it. The cards
	 * in the list have the same parts. Left out, it is drawn as the menus
	 * are, and Critical with a border in the chosen row's color. */
	struct {
		struct theme_bar_item card, card_hover, critical, critical_hover;
		char *font, *app_font, *title_font;
		int width, spacing;
		int gap, margin;          /* between them; and to the edge */
		int icon_size;            /* 0: none */
		struct theme_bar_item app, title, body;
		struct theme_color critical_title;
		struct theme_bar_item button, button_hover, close, close_hover;
		char *close_label;
	} notification;

	/* The list that the bell opens (NotificationPanel): a title and Clear
	 * all, the Do not disturb switch, and a card (Item) for each, or a note
	 * that there are none. A part left out is drawn as StatusPanel's,
	 * Scrollbar as StartMenu's. */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font, *title_font;
		int width, spacing;
		int height;               /* at most */
		struct theme_bar_item title, note, item, item_hover;
		struct theme_bar_item button, button_hover;
		struct theme_bar_item quiet, quiet_hover, quiet_on, quiet_on_hover;
		struct theme_look scrollbar;
		struct theme_bar_item thumb, thumb_hover;
		int scrollbar_width;      /* 0: none */
	} notice_panel;

	/* The systembar's settings (BarPanel): a title, a line for each thing on
	 * the bar with buttons to move it or take it off, a heading, and those
	 * that can be put on. A part left out is drawn as its Menu counterpart:
	 * Heading as a separator's label, Button.Hover as Selected. */
	struct {
		struct theme_look look;
		struct theme_box padding;
		char *font, *title_font;
		int width, spacing;
		struct theme_bar_item title, heading;
		struct theme_bar_item item, item_hover;
		struct theme_bar_item item_selected, item_selected_hover;
		struct theme_bar_item button, button_hover;
		char *earlier, *later, *remove, *add; /* the marks on buttons */
	} bar_panel;

	/* The wallpaper the theme suggests: a picture in its folder (a full
	 * path, or NULL), how it is fitted, and the color under it. The
	 * user's Wallpaper settings win over each. */
	struct {
		char *image;
		enum theme_wallpaper_mode mode;
		double focus[2];
		struct theme_color color;
	} wallpaper;

	/* The GTK theme that goes with it, for apps: its name, "dark" or
	 * "light", and its folder if the theme holds it; each may be NULL. */
	struct {
		char *name, *colors, *dir;
	} gtk;

	/* The look of terminals. A color the theme leaves out comes from
	 * its GTK theme's own colors, if it holds one; one that neither has is not
	 * set, and stays the terminal's. */
	struct {
		struct theme_color color[THEME_TERMINAL_COLORS];
		bool set[THEME_TERMINAL_COLORS];
		int pad_x, pad_y; /* room around the text; -1: the terminal's own */
	} terminal;
};

/* What reads a theme's PNGs: png_load (png.h), which decodes them here,
 * unless another is set. The compositor sets one that has a helper program
 * decode them. */
typedef cairo_surface_t *(*theme_image_fn)(const char *path, int max_side,
	char *err, size_t err_len);
void theme_set_image_loader(theme_image_fn fn);

/* The plain built-in theme. */
struct theme *theme_builtin(void);

/* The theme in folder name, searched for in each of dirs (NULL-terminated)
 * in turn. Falls back to the built-in theme. */
struct theme *theme_load(const char *name, const char *const *dirs,
	conf_warn_fn warn, void *data);

/* The theme in this folder. */
struct theme *theme_load_dir(const char *dir, conf_warn_fn warn, void *data);

void theme_destroy(struct theme *theme);

/* The name a Variant block uses, such as "Dialog". */
const char *theme_variant_name(enum theme_variant variant);

/* The look for a window: the first variant in enum order whose bit
 * (1 << variant) is set in kinds and that the theme has, else the theme. */
const struct theme *theme_pick(const struct theme *theme, unsigned kinds);

/* The smallest width a resize zone can have, whatever the theme says. */
#define THEME_MIN_GRAB 4
/* The largest width or height a theme picture may have (§19). */
#define THEME_MAX_IMAGE_SIDE 4096
#define THEME_MAX_ICON_SIZE 256
/* The most a border, padding, gap or height may be; a distance along a
 * window or its smallest size; and a font's size. More would leave no room
 * for the window, or need gigabytes to draw. */
#define THEME_MAX_THICK 256
#define THEME_MAX_LENGTH 1000
#define THEME_MAX_FONT 200

#endif
