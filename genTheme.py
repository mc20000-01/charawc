#!/usr/bin/env python3
import json
import math
import os
import re
import struct
import tempfile
import zlib
import argparse
import shutil
import subprocess
from pathlib import Path

ICON_THEME = 'sand'
ICON_BASE_THEME = 'breeze-dark'
CURSOR_THEME = 'sand'
CURSOR_SIZE = 24
CURSOR_SIZES = (24, 32, 48, 64, 96)

CURSOR_ALIASES = {
  'default': 'left_ptr',
  'arrow': 'left_ptr',
  'top_left_arrow': 'left_ptr',
  'fleur': 'move',
  'cross': 'crosshair',
  'pointer': 'hand2',
  'top_side': 'ns-resize',
  'n-resize': 'ns-resize',
  'bottom_side': 'ns-resize',
  's-resize': 'ns-resize',
  'question_arrow': 'help',
  'whats_this': 'help',
  'progress': 'left_ptr_watch',
  'half-busy': 'left_ptr_watch',
  'wait': 'watch',
  'cell': 'crosshair',
  'plus': 'crosshair',
  'xterm': 'text',
  'ibeam': 'text',
  'vertical-text': 'text',
  'dnd-link': 'alias',
  'link': 'alias',
  'dnd-copy': 'copy',
  'dnd-move': 'move',
  'dnd-ask': 'copy',
  'no-drop': 'not-allowed',
  'dnd-no-drop': 'not-allowed',
  'forbidden': 'not-allowed',
  'crossed_circle': 'not-allowed',
  'grab': 'hand2',
  'openhand': 'hand2',
  'hand1': 'hand2',
  'grabbing': 'hand2',
  'closedhand': 'hand2',
  'e-resize': 'ew-resize',
  'right_side': 'ew-resize',
  'sb_h_double_arrow': 'ew-resize',
  'w-resize': 'ew-resize',
  'left_side': 'ew-resize',
  'h_double_arrow': 'ew-resize',
  'col-resize': 'ew-resize',
  'split_h': 'ew-resize',
  'ne-resize': 'nesw-resize',
  'top_right_corner': 'nesw-resize',
  'sw-resize': 'nesw-resize',
  'bottom_left_corner': 'nesw-resize',
  'fd_double_arrow': 'nesw-resize',
  'size_bdiag': 'nesw-resize',
  'nw-resize': 'nwse-resize',
  'top_left_corner': 'nwse-resize',
  'se-resize': 'nwse-resize',
  'bottom_right_corner': 'nwse-resize',
  'bd_double_arrow': 'nwse-resize',
  'size_fdiag': 'nwse-resize',
  'sb_v_double_arrow': 'ns-resize',
  'v_double_arrow': 'ns-resize',
  'row-resize': 'ns-resize',
  'split_v': 'ns-resize',
  'all-scroll': 'move',
  'all-resize': 'move',
  'zoom_in': 'zoom-in',
  'zoom_out': 'zoom-out',
}
UI_FONT = 'Adwaita Sans'
MONO_FONT = 'Sarasa Mono J Nerd Font'
FONT_SIZE = 10
GTK_THEME = 'Adwaita-dark'
LUCIDE_STROKE = 1.75
LUCIDE_DIR = Path(__file__).resolve().parent / 'assets' / 'lucide'

ICON_CONTEXTS = {
  'actions': 'Actions',
  'apps': 'Applications',
  'devices': 'Devices',
  'mimetypes': 'MimeTypes',
  'places': 'Places',
  'status': 'Status',
}

ICON_MAP = {
  'actions': {
    'edit-copy': 'copy',
    'edit-cut': 'scissors',
    'edit-paste': 'clipboard',
    'edit-delete': 'trash-2',
    'edit-find': 'search',
    'edit-find-replace': 'search',
    'edit-undo': 'undo-2',
    'edit-redo': 'redo-2',
    'document-new': 'file-plus',
    'document-open': 'folder-open',
    'document-save': 'save',
    'document-save-as': 'save',
    'document-print': 'printer',
    'view-refresh': 'refresh-cw',
    'view-fullscreen': 'maximize-2',
    'view-restore': 'minimize-2',
    'window-close': 'x',
    'window-minimize': 'minus',
    'window-maximize': 'maximize-2',
    'window-restore': 'minimize-2',
    'list-add': 'plus',
    'list-remove': 'minus',
    'go-previous': 'chevron-left',
    'go-next': 'chevron-right',
    'go-up': 'chevron-up',
    'go-down': 'chevron-down',
    'go-first': 'skip-back',
    'go-last': 'skip-forward',
    'zoom-in': 'zoom-in',
    'zoom-out': 'zoom-out',
    'open-menu': 'menu',
    'view-more': 'ellipsis',
    'view-more-horizontal': 'ellipsis',
    'view-more-vertical': 'ellipsis-vertical',
    'sidebar-show': 'panel-left',
    'media-playback-start': 'play',
    'media-playback-pause': 'pause',
    'media-playback-stop': 'square',
    'media-record': 'circle',
    'media-skip-backward': 'skip-back',
    'media-skip-forward': 'skip-forward',
    'media-seek-backward': 'rewind',
    'media-seek-forward': 'fast-forward',
  },
  'apps': {
    'utilities-terminal': 'terminal',
    'accessories-text-editor': 'file-pen',
    'web-browser': 'globe',
    'internet-web-browser': 'globe',
    'system-file-manager': 'folder',
    'preferences-system': 'settings',
    'applications-system': 'settings',
    'media-player': 'play',
    'audio-player': 'music',
  },
  'devices': {
    'computer': 'monitor',
    'drive-harddisk': 'hard-drive',
    'audio-card': 'speaker',
    'input-keyboard': 'keyboard',
    'input-mouse': 'mouse',
    'camera-photo': 'camera',
    'camera-video': 'video',
    'phone': 'smartphone',
    'printer': 'printer',
    'usb': 'usb',
  },
  'mimetypes': {
    'text-x-generic': 'file-text',
    'text-plain': 'file-text',
    'application-pdf': 'file-text',
    'image-x-generic': 'image',
    'video-x-generic': 'film',
    'audio-x-generic': 'music',
    'application-x-archive': 'archive',
    'package-x-generic': 'package',
    'application-x-executable': 'file-code',
    'text-x-script': 'file-code',
    'text-html': 'file-code',
    'application-json': 'file-json',
  },
  'places': {
    'folder': 'folder',
    'folder-open': 'folder-open',
    'folder-drag-accept': 'folder-open',
    'user-home': 'house',
    'user-trash': 'trash-2',
    'user-trash-full': 'trash-2',
    'user-bookmarks': 'bookmark',
    'user-desktop': 'monitor',
    'network-server': 'server',
    'network-workgroup': 'network',
  },
  'status': {
    'dialog-information': 'info',
    'dialog-warning': 'triangle-alert',
    'dialog-error': 'circle-alert',
    'dialog-question': 'circle-help',
    'dialog-password': 'lock',
    'emblem-important': 'circle-alert',
    'emblem-ok': 'circle-check',
    'emblem-readonly': 'lock',
    'audio-volume-high': 'volume-2',
    'audio-volume-medium': 'volume-1',
    'audio-volume-muted': 'volume-x',
    'network-wireless': 'wifi',
    'network-wired': 'ethernet-port',
    'battery-full': 'battery-full',
    'battery-caution': 'battery-warning',
    'bluetooth-active': 'bluetooth',
    'notifications': 'bell',
    'notifications-disabled': 'bell-off',
    'microphone-sensitivity-high': 'mic',
  },
}

def clamp(v, lo, hi):
  return lo if v < lo else hi if v > hi else v

def hslToRgb(h, s, l):
  h = (h % 360) / 360.0
  s = clamp(s, 0, 100) / 100.0
  l = clamp(l, 0, 100) / 100.0
  def hue(p, q, t):
    if t < 0: t += 1
    if t > 1: t -= 1
    if t < 1/6: return p + (q - p) * 6 * t
    if t < 1/2: return q
    if t < 2/3: return p + (q - p) * (2/3 - t) * 6
    return p
  if s == 0:
    r = g = b = l
  else:
    q = l * (1 + s) if l < 0.5 else l + s - l * s
    p = 2 * l - q
    r = hue(p, q, h + 1/3)
    g = hue(p, q, h)
    b = hue(p, q, h - 1/3)
  return tuple(int(round(clamp(x, 0, 1) * 255)) for x in (r, g, b))

def rgbToHex(rgb):
  return '#%02x%02x%02x' % rgb

def hexToRgb(hexColor):
  h = hexColor.lstrip('#')
  if len(h) == 8:
    h = h[2:]
  return tuple(int(h[i:i+2], 16) for i in (0, 2, 4))

def mix(a, b, t):
  ar, ag, ab = hexToRgb(a)
  br, bg, bb = hexToRgb(b)
  return rgbToHex((int(round(ar + (br-ar)*t)), int(round(ag + (bg-ag)*t)), int(round(ab + (bb-ab)*t))))

def withAlpha(hexColor, alpha):
  r, g, b = hexToRgb(hexColor)
  return 'rgba(%d, %d, %d, %.3f)' % (r, g, b, alpha)

def withAlphaHex(hexColor, alpha):
  alpha = int(round(min(max(alpha, 0), 1) * 255))
  return '#%02x%s' % (alpha, hexColor.lstrip('#')[-6:].lower())

def requireHex(value, label):
  if not isinstance(value, str) or len(value) not in (7, 9) or value[0] != '#':
    raise SystemExit(f'palette: {label} must be #RRGGBB or #AARRGGBB')
  try:
    int(value[1:], 16)
  except ValueError:
    raise SystemExit(f'palette: {label} is not hexadecimal')
  return value

def validatePalette(palette):
  required = ['canvas', 'surface', 'indigo', 'mauve', 'petal', 'orchid',
              'lilac', 'lavender', 'purple', 'grape', 'charcoal', 'magenta',
              'mint', 'sky', 'butter']
  colors = palette.get('colors')
  if not isinstance(colors, dict):
    raise SystemExit('palette: colors must be an object')
  for name in required:
    if name not in colors:
      raise SystemExit(f'palette: missing colors.{name}')
    requireHex(colors[name], f'colors.{name}')
  seed = palette.get('seedHue', 286)
  if not isinstance(seed, (int, float)) or not 0 <= seed < 360:
    raise SystemExit('palette: seedHue must be 0 to 359')
  radius = palette.get('radius', 12)
  if not isinstance(radius, int) or not 0 <= radius <= 64:
    raise SystemExit('palette: radius must be an integer from 0 to 64')
  if palette.get('dark', True) is not True:
    raise SystemExit('palette: this theme is dark only')
  for name, value in palette.get('roles', {}).items():
    if isinstance(value, str):
      requireHex(value, f'roles.{name}') if value.startswith('#') else None
  glass = palette.get('glass', {})
  if not isinstance(glass, dict):
    raise SystemExit('palette: glass must be an object')
  for name in ('titlebarOpacity', 'barOpacity', 'borderOpacity', 'highlightOpacity'):
    value = glass.get(name)
    if value is not None and (not isinstance(value, (int, float)) or not 0 <= value <= 1):
      raise SystemExit(f'palette: glass.{name} must be from 0 to 1')
  return palette

def loadPalette(path):
  palette = validatePalette(json.loads(Path(path).read_text()))
  colors = dict(palette['colors'])
  seed = palette.get('seedHue', 286)
  derivedSpec = palette.get('derived', {})
  defaults = {
    'primary': {'h': seed, 's': 56, 'l': 82},
    'secondary': {'h': (seed + 18) % 360, 's': 38, 'l': 68},
    'deep': {'h': seed, 's': 36, 'l': 24},
    'vivid': {'h': seed, 's': 68, 'l': 54},
  }
  for name, spec in defaults.items():
    spec = derivedSpec.get(name, spec)
    colors[name] = rgbToHex(hslToRgb(spec['h'], spec['s'], spec['l']))
  roles = {}
  for role, value in palette.get('roles', {}).items():
    roles[role] = colors.get(value, value)
  roles.setdefault('bg', colors['canvas'])
  roles.setdefault('bgAlt', colors['surface'])
  roles.setdefault('bgRaised', '#141418')
  roles.setdefault('fg', '#efe7f2')
  roles.setdefault('fgMuted', colors['lilac'])
  roles.setdefault('accent', colors['primary'])
  roles.setdefault('accentAlt', colors['secondary'])
  roles.setdefault('accentDeep', colors['deep'])
  roles.setdefault('accentVivid', colors['vivid'])
  roles.setdefault('border', '#2a2633')
  roles.setdefault('borderFocus', colors['primary'])
  roles.setdefault('danger', colors['magenta'])
  roles.setdefault('success', colors['mint'])
  roles.setdefault('warning', colors['butter'])
  roles.setdefault('info', colors['sky'])
  glassSpec = palette.get('glass', {})
  palette['glass'] = {
    'titlebar': withAlphaHex(roles['bgAlt'], glassSpec.get('titlebarOpacity', 0.84)),
    'bar': withAlphaHex(roles['bgAlt'], glassSpec.get('barOpacity', 0.8)),
    'border': withAlphaHex(roles['borderFocus'], glassSpec.get('borderOpacity', 0.72)),
    'highlight': withAlphaHex(roles['accent'], glassSpec.get('highlightOpacity', 0.4)),
  }
  palette['resolved'] = colors
  palette['roleColors'] = roles
  return palette

def ensure(path):
  Path(path).parent.mkdir(parents=True, exist_ok=True)
  return path

def writeFile(path, content):
  target = Path(ensure(path))
  temporary = target.with_name(target.name + '.tmp')
  temporary.write_text(content)
  os.replace(temporary, target)
  print(path)

def gtkSettings():
  return f'''[Settings]
gtk-application-prefer-dark-theme=1
gtk-theme-name={GTK_THEME}
gtk-icon-theme-name={ICON_THEME}
gtk-cursor-theme-name={CURSOR_THEME}
gtk-cursor-theme-size={CURSOR_SIZE}
gtk-font-name={UI_FONT} {FONT_SIZE}
gtk-monospace-font-name={MONO_FONT} {FONT_SIZE}
'''

def gtkCss(p):
  c = p['roleColors']
  r = p.get('radius', 12)
  return f'''@define-color sand_bg {c['bg']};
@define-color sand_bg_alt {c['bgAlt']};
@define-color sand_bg_raised {c['bgRaised']};
@define-color sand_fg {c['fg']};
@define-color sand_fg_muted {c['fgMuted']};
@define-color sand_accent {c['accent']};
@define-color sand_accent_alt {c['accentAlt']};
@define-color sand_border {c['border']};
@define-color sand_danger {c['danger']};
@define-color sand_success {c['success']};
@define-color sand_warning {c['warning']};

* {{
  border-radius: {r}px;
  outline-color: {c['accent']};
}}

window, .background {{
  background-color: @sand_bg;
  color: @sand_fg;
}}

button {{
  background-image: none;
  background-color: @sand_bg_raised;
  color: @sand_fg;
  border: 1px solid @sand_border;
  border-radius: {r}px;
  padding: 4px 10px;
}}

button:hover {{
  background-color: {mix(c['bgRaised'], c['accent'], 0.18)};
  border-color: {c['accent']};
}}

button:checked, button.suggested-action {{
  background-color: {mix(c['accentDeep'], c['accent'], 0.35)};
  color: @sand_fg;
  border-color: @sand_accent;
}}

entry, textview, .view {{
  background-color: @sand_bg_alt;
  color: @sand_fg;
  border: 1px solid @sand_border;
  border-radius: {r}px;
}}

entry:focus, textview:focus {{
  border-color: @sand_accent;
  box-shadow: 0 0 0 1px @sand_accent;
}}

headerbar, .titlebar {{
  background-image: none;
  background-color: @sand_bg_alt;
  color: @sand_fg;
  border-bottom: 1px solid @sand_border;
}}

popover, menu, .menu, .context-menu {{
  background-color: @sand_bg_raised;
  color: @sand_fg;
  border: 1px solid @sand_border;
  border-radius: {r}px;
}}

tooltip {{
  background-color: @sand_bg_raised;
  color: @sand_fg;
  border: 1px solid @sand_border;
  border-radius: {r}px;
}}

selection, *:selected {{
  background-color: {mix(c['accentDeep'], c['accent'], 0.45)};
  color: @sand_fg;
}}

scrollbar slider {{
  background-color: {mix(c['border'], c['accent'], 0.25)};
  border-radius: {r}px;
  min-width: 6px;
  min-height: 6px;
}}

check, radio {{
  background-color: @sand_bg_alt;
  border: 1px solid @sand_border;
}}

check:checked, radio:checked {{
  background-color: @sand_accent;
  color: @sand_bg;
}}
'''

def gtk4Css(p):
  c = p['roleColors']
  r = p.get('radius', 12)
  return gtkCss(p) + f'''
@define-color accent_bg_color {c['accent']};
@define-color accent_fg_color {c['bg']};
@define-color accent_color {c['accent']};
@define-color window_bg_color {c['bg']};
@define-color window_fg_color {c['fg']};
@define-color view_bg_color {c['bgAlt']};
@define-color view_fg_color {c['fg']};
@define-color headerbar_bg_color {c['bgAlt']};
@define-color headerbar_fg_color {c['fg']};
@define-color card_bg_color {c['bgRaised']};
@define-color card_fg_color {c['fg']};
@define-color popover_bg_color {c['bgRaised']};
@define-color popover_fg_color {c['fg']};
@define-color dialog_bg_color {c['bgRaised']};
@define-color dialog_fg_color {c['fg']};
@define-color sidebar_bg_color {c['bgAlt']};
@define-color sidebar_fg_color {c['fg']};
@define-color warning_bg_color {c['warning']};
@define-color warning_fg_color {c['bg']};
@define-color error_bg_color {c['danger']};
@define-color error_fg_color {c['fg']};
@define-color success_bg_color {c['success']};
@define-color success_fg_color {c['bg']};
'''

def kvantumConfig(p):
  c = p['roleColors']
  def q(hexColor):
    r, g, b = hexToRgb(hexColor)
    return f'#{r},{g},{b}'
  return f'''[%General]
author=sand
comment=SandUI dark theme
left_tabs=true
attached_tabs=false
embedded_tabs=false
joined_inactive_tabs=true
composite=true
menu_shadow_depth=6
tooltip_shadow_depth=2
splitter_width=7
scroll_width=10
scroll_arrows=false
scroll_min_extent=36
slider_width=4
slider_handle_width=16
slider_handle_length=16
center_toolbar_handle=true
check_size=16
textless_progressbar=false
progressbar_thickness=4
menubar_mouse_tracking=true
toolbutton_style=0
click_behavior=0
translucent_windows=false
blurring=false
popup_blurring=false
vertical_spin_indicators=false
spin_button_width=20
fill_rubberband=false
merge_menubar_with_toolbar=true
small_icon_size=16
large_icon_size=32
button_icon_size=16
toolbar_icon_size=16
combo_as_lineedit=true
combo_focus_rect=false
groupbox_top_label=true
inline_spin_indicators=true
layout_spacing=4
layout_margin=4
scrollbar_in_view=false
transient_scrollbar=false
transient_groove=false
submenu_overlap=0
tooltip_delay=-1
tree_branch_line=true
no_window_pattern=false
opaque=kaffeine,kmplayer,subtitlecomposer,kdenlive,vlc,smplayer,smplayer2,avidemux,avidemux2_qt4,avidemux3_qt4,avidemux3_qt5,kamoso,QtCreator,VirtualBox,VirtualBoxVM,trojita,dragon,digikam
reduce_window_opacity=0
respect_DE=true
scrollable_menu=true
submenu_delay=250

[GeneralColors]
window.color={q(c['bg'])}
base.color={q(c['bgAlt'])}
alt.base.color={q(c['bgRaised'])}
button.color={q(c['bgRaised'])}
light.color={q(mix(c['bgRaised'], c['fg'], 0.08))}
mid.light.color={q(mix(c['bgRaised'], c['fg'], 0.05))}
dark.color={q(c['bg'])}
mid.color={q(c['border'])}
highlight.color={q(mix(c['accentDeep'], c['accent'], 0.45))}
inactive.highlight.color={q(mix(c['accentDeep'], c['accent'], 0.25))}
text.color={q(c['fg'])}
window.text.color={q(c['fg'])}
button.text.color={q(c['fg'])}
disabled.text.color={q(mix(c['fgMuted'], c['bg'], 0.35))}
tooltip.text.color={q(c['fg'])}
highlight.text.color={q(c['fg'])}
link.color={q(c['accent'])}
link.visited.color={q(c['accentAlt'])}
progress.indicator.text.color={q(c['fg'])}

[Hacks]
transparent_ktitle_label=true
transparent_dolphin_view=false
transparent_pcmanfm_sidepane=false
blur_translucent=false
transparent_menutitle=false
respect_darkness=true
force_size_grip=true
iconless_pushbutton=true
iconless_menu=false
disabled_icon_opacity=70
lxqtmainmenu_iconsize=16
normal_default_pushbutton=true
single_top_toolbar=true
tint_on_mouseover=0
transparent_pcmanfm_view=false
no_selection_tint=true
transparent_arrow_button=true

[PanelButtonCommand]
frame=true
frame.element=button
frame.top=4
frame.bottom=4
frame.left=4
frame.right=4
interior=true
interior.element=button
indicator.size=8
text.normal.color={q(c['fg'])}
text.focus.color={q(c['fg'])}
text.press.color={q(c['fg'])}
text.toggle.color={q(c['fg'])}
text.shadow=0
text.margin=4
text.iconspacing=4
indicator.element=arrow
text.margin.top=2
text.margin.bottom=2
text.margin.left=4
text.margin.right=4
frame.expansion=0

[PanelButtonTool]
inherits=PanelButtonCommand

[ToolbarButton]
inherits=PanelButtonCommand

[Dock]
inherits=PanelButtonCommand
interior.element=dock
frame.element=dock
frame.top=1
frame.bottom=1
frame.left=1
frame.right=1
text.normal.color={q(c['fg'])}

[DockTitle]
inherits=PanelButtonCommand
frame=false
interior=false
text.normal.color={q(c['fg'])}
text.focus.color={q(c['fg'])}
text.bold=true

[IndicatorSpinBox]
inherits=PanelButtonCommand
frame=true
interior=true
frame.top=2
frame.bottom=2
frame.left=2
frame.right=2
indicator.element=spin
indicator.size=8
text.normal.color={q(c['fg'])}

[LineEdit]
inherits=PanelButtonCommand
frame.element=lineedit
interior.element=lineedit
text.margin.left=4
text.margin.right=4

[DropDownButton]
inherits=PanelButtonCommand
indicator.element=arrow-down

[ToolboxTab]
inherits=PanelButtonCommand
text.normal.color={q(c['fg'])}
text.focus.color={q(c['accent'])}

[Tab]
inherits=PanelButtonCommand
focusFrame=true
interior.element=tab
frame.element=tab
indicator.element=tab
text.normal.color={q(c['fgMuted'])}
text.focus.color={q(c['fg'])}
text.toggle.color={q(c['fg'])}

[TreeExpander]
inherits=PanelButtonCommand
indicator.element=arrow

[FolderPlus]
inherits=PanelButtonCommand
indicator.element=plus

[FolderMinus]
inherits=PanelButtonCommand
indicator.element=minus

[HeaderSection]
inherits=PanelButtonCommand
interior.element=header
frame.element=header
frame.top=1
frame.bottom=1
frame.left=1
frame.right=1
text.normal.color={q(c['fg'])}
text.focus.color={q(c['accent'])}
text.toggle.color={q(c['fg'])}

[MenuBar]
inherits=PanelButtonCommand
frame=false
interior=false

[MenuBarItem]
inherits=PanelButtonCommand
interior=true
interior.element=menubaritem
frame.element=menubaritem
text.normal.color={q(c['fg'])}
text.focus.color={q(c['accent'])}

[Menu]
inherits=PanelButtonCommand
frame.top=6
frame.bottom=6
frame.left=6
frame.right=6
frame.element=menu
interior.element=menu
text.normal.color={q(c['fg'])}

[MenuItem]
inherits=PanelButtonCommand
frame=true
frame.element=menuitem
interior.element=menuitem
text.normal.color={q(c['fg'])}
text.focus.color={q(c['fg'])}
text.margin.top=2
text.margin.bottom=2
text.margin.left=6
text.margin.right=6

[Progressbar]
inherits=PanelButtonCommand
frame.element=progress
interior.element=progress
text.normal.color={q(c['fg'])}
text.focus.color={q(c['fg'])}
text.press.color={q(c['fg'])}
text.toggle.color={q(c['fg'])}

[ProgressbarContents]
inherits=PanelButtonCommand
frame=true
frame.element=progress-pattern
interior.element=progress-pattern

[ItemView]
inherits=PanelButtonCommand
frame.element=itemview
interior.element=itemview
text.margin=2
text.normal.color={q(c['fg'])}
text.focus.color={q(c['fg'])}
text.press.color={q(c['fg'])}
text.toggle.color={q(c['fg'])}

[Splitter]
inherits=PanelButtonCommand
interior.element=splitter
frame.element=splitter
frame.top=0
frame.bottom=0
frame.left=1
frame.right=1

[Scrollbar]
inherits=PanelButtonCommand

[ScrollbarSlider]
inherits=PanelButtonCommand
frame.element=scrollbarslider
interior.element=scrollbarslider
frame.top=2
frame.bottom=2
frame.left=2
frame.right=2

[ScrollbarGroove]
inherits=PanelButtonCommand
interior=false
frame=false

[Slider]
inherits=PanelButtonCommand
frame.element=slider
interior.element=slider
frame.top=2
frame.bottom=2
frame.left=2
frame.right=2

[SliderCursor]
inherits=PanelButtonCommand
frame=false
interior.element=slidercursor

[SizeGrip]
inherits=PanelButtonCommand
indicator.element=resize-grip

[ToolTip]
inherits=PanelButtonCommand
frame.top=4
frame.bottom=4
frame.left=4
frame.right=4
interior=true
interior.element=tooltip
frame.element=tooltip
text.normal.color={q(c['fg'])}

[Window]
interior=true
interior.element=window
'''

def qtColorString(hexColor):
  r, g, b = hexToRgb(hexColor)
  return f'{r}, {g}, {b}'

def qtConf(p):
  c = p['roleColors']
  active = [
    ('window', c['bg']), ('windowText', c['fg']), ('base', c['bgAlt']),
    ('alternateBase', c['bgRaised']), ('toolTipBase', c['bgRaised']), ('toolTipText', c['fg']),
    ('text', c['fg']), ('button', c['bgRaised']), ('buttonText', c['fg']),
    ('brightText', c['fg']), ('highlight', mix(c['accentDeep'], c['accent'], 0.45)),
    ('highlightedText', c['fg']), ('link', c['accent']), ('linkVisited', c['accentAlt']),
    ('placeholderText', c['fgMuted'])
  ]
  def makeGroup(values):
    parts = []
    for name, value in values:
      parts.append(qtColorString(value))
      parts.append(qtColorString(value))
    return ', '.join(parts)
  inactive = [
    ('window', c['bg']), ('windowText', c['fgMuted']), ('base', c['bgAlt']),
    ('alternateBase', c['bgRaised']), ('toolTipBase', c['bgRaised']), ('toolTipText', c['fgMuted']),
    ('text', c['fgMuted']), ('button', c['bgRaised']), ('buttonText', c['fgMuted']),
    ('brightText', c['fgMuted']), ('highlight', mix(c['accentDeep'], c['accent'], 0.30)),
    ('highlightedText', c['fg']), ('link', c['accent']), ('linkVisited', c['accentAlt']),
    ('placeholderText', c['fgMuted'])
  ]
  disabled = [
    ('window', c['bg']), ('windowText', mix(c['fgMuted'], c['bg'], 0.35)), ('base', c['bgAlt']),
    ('alternateBase', c['bgRaised']), ('toolTipBase', c['bgRaised']), ('toolTipText', mix(c['fgMuted'], c['bg'], 0.35)),
    ('text', mix(c['fgMuted'], c['bg'], 0.35)), ('button', c['bgRaised']), ('buttonText', mix(c['fgMuted'], c['bg'], 0.35)),
    ('brightText', mix(c['fgMuted'], c['bg'], 0.35)), ('highlight', mix(c['accentDeep'], c['accent'], 0.20)),
    ('highlightedText', mix(c['fgMuted'], c['bg'], 0.35)), ('link', c['accent']), ('linkVisited', c['accentAlt']),
    ('placeholderText', mix(c['fgMuted'], c['bg'], 0.45))
  ]
  activeStr = makeGroup(active)
  inactiveStr = makeGroup(inactive)
  disabledStr = makeGroup(disabled)
  return f'''[Appearance]
color_scheme_path=
custom_palette=true
icon_theme={ICON_THEME}
standard_dialogs=default
style=kvantum

[Fonts]
fixed="{MONO_FONT},{FONT_SIZE},-1,5,400,0,0,0,0,0,0,0,0,0,0,1"
general="{UI_FONT},{FONT_SIZE},-1,5,400,0,0,0,0,0,0,0,0,0,0,1"

[Interface]
activate_item_on_single_click=1
buttonbox_layout=0
cursor_flash_time=1000
dialog_buttons_have_icons=1
double_click_interval=400
gui_effects=@Invalid()
keyboard_scheme=2
menus_have_icons=true
show_shortcuts_in_context_menus=true
stylesheets=@Invalid()
toolbutton_style=4
underline_shortcut=1
wheel_scroll_lines=3

[PaletteEditor]
geometry=@ByteArray(\\x1\\xd9\\xd0\\xcb\\0\\x3\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\x2\\x82\\0\\0\\x1\\xa4\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\x2\\x82\\0\\0\\x1\\xa4\\0\\0\\0\\0\\0\\0\\0\\0\\a\\x80\\0\\0\\0\\0\\0\\0\\0\\0\\0\\0\\x2\\x82\\0\\0\\x1\\xa4)

[SettingsWindow]
geometry=@ByteArray()

[ColorScheme]
active_colors={activeStr}
inactive_colors={inactiveStr}
disabled_colors={disabledStr}
'''

def kvantumKvconfig():
  return '''[%General]
theme=Sand
'''

def fontconfigXml():
  return f'''<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <alias>
    <family>monospace</family>
    <prefer>
      <family>{MONO_FONT}</family>
    </prefer>
  </alias>
  <alias>
    <family>ui-monospace</family>
    <prefer>
      <family>{MONO_FONT}</family>
    </prefer>
  </alias>
  <alias>
    <family>sans-serif</family>
    <prefer>
      <family>{UI_FONT}</family>
      <family>Liberation Sans</family>
      <family>Nimbus Sans</family>
    </prefer>
  </alias>
  <alias>
    <family>serif</family>
    <prefer>
      <family>Liberation Serif</family>
      <family>Nimbus Roman</family>
    </prefer>
  </alias>
  <match target="pattern">
    <test name="family" qual="any">
      <string>system-ui</string>
    </test>
    <edit name="family" mode="assign" binding="strong">
      <string>sans-serif</string>
    </edit>
  </match>
</fontconfig>
'''

def paletteLua(p):
  c = p['resolved']
  r = p['roleColors']
  glass = {
    'titlebar': '#d60c0c0e',
    'bar': '#cc0c0c0e',
    'border': '#b8' + r['accent'].lstrip('#'),
    'highlight': '#66' + r['accent'].lstrip('#'),
  }
  lines = ['local palette = {', '  colors = {']
  for k in ['canvas','surface','indigo','mauve','petal','orchid','lilac','lavender','purple','grape','charcoal','magenta','mint','sky','butter','primary','secondary','deep','vivid']:
    lines.append(f"    {k} = '{c[k]}',")
  lines.append('  },')
  lines.append('  roles = {')
  for k, v in r.items():
    lines.append(f"    {k} = '{v}',")
  lines.append('  },')
  lines.append('  glass = {')
  for k, v in glass.items():
    lines.append(f"    {k} = '{v}',")
  lines.append('  },')
  lines.append(f"  radius = {p.get('radius', 12)},")
  lines.append('  seedHue = ' + str(p.get('seedHue', 286)) + ',')
  lines.append('}')
  lines.append('return palette')
  return '\n'.join(lines) + '\n'

def luaHex(hexColor):
  h = hexColor.lstrip('#')
  if len(h) == 6:
    return '0xff' + h.lower()
  if len(h) == 8:
    return '0x' + h.lower()
  return '0xff000000'

def charawcPaletteLua(p):
  r = p['roleColors']
  return f'''local palette = {{
  focused = {luaHex(r['accent'])},
  unfocused = {luaHex(r['border'])},
  background = {luaHex(r['bg'])},
  surface = {luaHex(r['bgAlt'])},
  raised = {luaHex(r['bgRaised'])},
  foreground = {luaHex(r['fg'])},
  muted = {luaHex(r['fgMuted'])},
  accent = {luaHex(r['accent'])},
  accentAlt = {luaHex(r['accentAlt'])},
  danger = {luaHex(r['danger'])},
  success = {luaHex(r['success'])},
  warning = {luaHex(r['warning'])},
  info = {luaHex(r['info'])},
  glass = {{
    titlebar = {luaHex(p['glass']['titlebar'])},
    bar = {luaHex(p['glass']['bar'])},
    border = {luaHex(p['glass']['border'])},
    highlight = {luaHex(p['glass']['highlight'])},
  }},
  radius = {p.get('radius', 12)},
}}
return palette
'''

def lucideSvg(name, color):
  source = (LUCIDE_DIR / f'{name}.svg')
  if not source.is_file():
    raise SystemExit(f'icons: missing vendored asset {source}')
  svg = source.read_text()
  if 'stroke="currentColor"' not in svg:
    raise SystemExit(f'icons: {source.name} has no currentColor stroke')
  svg = svg.replace('stroke="currentColor"', f'stroke="{color}"', 1)
  svg = svg.replace('stroke-width="2"', f'stroke-width="{LUCIDE_STROKE}"', 1)
  return re.sub(r'\s*class="lucide[^"]*"', '', svg)

def sandIndexTheme():
  directories = [f'scalable/{category}' for category in ICON_CONTEXTS]
  lines = [
    '[Icon Theme]',
    'Name=Sand',
    'Comment=SandUI Lucide icons over Breeze Dark',
    f'Inherits={ICON_BASE_THEME},hicolor',
    '',
    'Directories=' + ','.join(directories),
    '',
  ]
  for category, context in ICON_CONTEXTS.items():
    lines.append(f'[scalable/{category}]')
    lines.append('Size=24')
    lines.append('MinSize=16')
    lines.append('MaxSize=256')
    lines.append('Type=Scalable')
    lines.append(f'Context={context}')
    lines.append('')
  return '\n'.join(lines)

def generateIcons(p, themeRoot):
  color = p['roleColors']['fg']
  iconDir = Path(themeRoot) / 'icons' / ICON_THEME
  if iconDir.exists():
    shutil.rmtree(iconDir)
  for category, icons in ICON_MAP.items():
    for themeName, lucideName in icons.items():
      writeFile(iconDir / 'scalable' / category / f'{themeName}.svg',
                lucideSvg(lucideName, color))
  writeFile(iconDir / 'index.theme', sandIndexTheme())

def cursorStroke(path, c, width=1.6, outline=3.4):
  return (f'<path d="{path}" fill="none" stroke="{c["bg"]}" stroke-width="{outline}" '
          'stroke-linecap="round" stroke-linejoin="round"/>'
          f'<path d="{path}" fill="none" stroke="{c["fg"]}" stroke-width="{width}" '
          'stroke-linecap="round" stroke-linejoin="round"/>')

def cursorArrow(c):
  return (f'<path d="M3.5 2 L3.5 18.6 L7.9 14.4 L10.5 20.9 L13.8 19.5 '
          f'L11.2 13.3 L17.8 12.9 Z" fill="{c["fg"]}" stroke="{c["bg"]}" '
          'stroke-width="1.1" stroke-linejoin="round"/>')

def cursorSpinner(c):
  radius = 2.8
  return (f'<circle cx="18.5" cy="18.5" r="3.6" fill="{c["bg"]}" '
          f'stroke="{c["bg"]}" stroke-width="1"/>'
          f'<path d="M18.5 {18.5 - radius} A{radius} {radius} 0 1 1 {18.5 - radius} 18.5" '
          f'fill="none" stroke="{c["accent"]}" stroke-width="1.8" stroke-linecap="round"/>')

def cursorWatch(c):
  hand = 'M12 7.2 V12 L15.3 14'
  return (f'<circle cx="12" cy="12" r="8.2" fill="none" stroke="{c["bg"]}" stroke-width="3.4"/>'
          f'<circle cx="12" cy="12" r="8.2" fill="none" stroke="{c["fg"]}" stroke-width="1.6"/>'
          f'<path d="{hand}" fill="none" stroke="{c["bg"]}" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"/>'
          f'<path d="{hand}" fill="none" stroke="{c["accent"]}" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/>'
          f'<path d="M12 2.8 V4.4 M12 19.6 V21.2 M2.8 12 H4.4 M19.6 12 H21.2" stroke="{c["fg"]}" stroke-width="1.4" stroke-linecap="round"/>')

def cursorText(c):
  return cursorStroke('M7.5 4.5 H16.5 M12 4.5 V19.5 M7.5 19.5 H16.5', c, 1.5, 3.2)

def cursorHand(c):
  path = ('M10.2 3.4 a1.7 1.7 0 0 1 3.4 0 V10.6 h0.4 V4.8 '
          'a1.7 1.7 0 0 1 3.4 0 V11 h0.4 V6.6 a1.7 1.7 0 0 1 3.4 0 V15 '
          'c0 4.1-2.9 6.8-6.9 6.8 h-1.5 c-2.1 0-3.8-1-4.8-3 L4.6 14.9 '
          'a1.7 1.7 0 0 1 2.9-1.8 L10.2 16.2 Z')
  return (f'<path d="{path}" fill="{c["fg"]}" stroke="{c["bg"]}" '
          'stroke-width="1.1" stroke-linejoin="round"/>')

def cursorCrosshair(c):
  return cursorStroke('M12 3 V8.4 M12 15.6 V21 M3 12 H8.4 M15.6 12 H21', c, 1.6, 3.2)

def cursorHelp(c):
  return (f'<circle cx="12" cy="12" r="8.2" fill="none" stroke="{c["bg"]}" stroke-width="3.4"/>'
          f'<circle cx="12" cy="12" r="8.2" fill="none" stroke="{c["fg"]}" stroke-width="1.6"/>'
          f'<path d="M9.7 9.8 a2.4 2.4 0 1 1 3.4 2.2 c-.7 0.3-1.1 0.9-1.1 1.7" '
          f'fill="none" stroke="{c["fg"]}" stroke-width="1.7" stroke-linecap="round"/>'
          f'<circle cx="12" cy="16.6" r="0.9" fill="{c["fg"]}"/>')

def cursorContextMenu(c):
  rect = (f'<rect x="3" y="3" width="11" height="13" rx="2.2" fill="none" '
          f'stroke="{c["bg"]}" stroke-width="3.2"/>'
          f'<rect x="3" y="3" width="11" height="13" rx="2.2" fill="none" '
          f'stroke="{c["fg"]}" stroke-width="1.5"/>')
  lines = (f'<path d="M6 7 H11.5 M6 10 H11.5 M6 13 H9.8" fill="none" '
           f'stroke="{c["fg"]}" stroke-width="1.4" stroke-linecap="round"/>')
  return rect + lines

def cursorMove(c):
  body = cursorStroke('M12 3 V21 M3 12 H21', c, 1.6, 3.2)
  tips = [
    'M12 1.6 L8.7 5.9 H15.3 Z',
    'M12 22.4 L8.7 18.1 H15.3 Z',
    'M1.6 12 L5.9 8.7 V15.3 Z',
    'M22.4 12 L18.1 8.7 V15.3 Z',
  ]
  for tip in tips:
    body += (f'<path d="{tip}" fill="{c["fg"]}" stroke="{c["bg"]}" '
             'stroke-width="1.1" stroke-linejoin="round"/>')
  return body

def cursorNotAllowed(c):
  return (f'<circle cx="12" cy="12" r="8.2" fill="none" stroke="{c["bg"]}" stroke-width="3.4"/>'
          f'<circle cx="12" cy="12" r="8.2" fill="none" stroke="{c["fg"]}" stroke-width="1.6"/>'
          + cursorStroke('M6.2 17.8 L17.8 6.2', c, 1.6, 3.2))

def cursorCopy(c):
  return (f'<path d="M5 15 V6.5 a2 2 0 0 1 2-2 H15.5" fill="none" stroke="{c["bg"]}" stroke-width="3.2" stroke-linecap="round"/>'
          f'<path d="M5 15 V6.5 a2 2 0 0 1 2-2 H15.5" fill="none" stroke="{c["fg"]}" stroke-width="1.5" stroke-linecap="round"/>'
          f'<rect x="8.5" y="8.5" width="11" height="11" rx="2" fill="{c["bg"]}" stroke="{c["bg"]}" stroke-width="3"/>'
          f'<rect x="8.5" y="8.5" width="11" height="11" rx="2" fill="{c["bg"]}" stroke="{c["fg"]}" stroke-width="1.5"/>')

def cursorAlias(c):
  return (cursorStroke('M9.5 14.5 L14.5 9.5', c, 1.6, 3.2)
          + cursorStroke('M8.8 12.6 L6.9 14.5 a3.5 3.5 0 0 0 4.9 4.9 L13.5 17.7', c, 1.6, 3.2)
          + cursorStroke('M15.2 11.4 L17.1 9.5 a3.5 3.5 0 0 0-4.9-4.9 L10.5 6.3', c, 1.6, 3.2))

def cursorZoom(c, inward):
  sign = 'M8.2 10.6 H13 M10.6 8.2 V13' if inward else 'M8.2 10.6 H13'
  return (cursorStroke('M15.6 15.6 L20.6 20.6', c, 2.0, 4.0)
          + f'<circle cx="10.6" cy="10.6" r="5.8" fill="none" stroke="{c["bg"]}" stroke-width="3.4"/>'
          + f'<circle cx="10.6" cy="10.6" r="5.8" fill="none" stroke="{c["fg"]}" stroke-width="1.6"/>'
          + f'<path d="{sign}" fill="none" stroke="{c["fg"]}" stroke-width="1.6" stroke-linecap="round"/>')

def cursorResize(c, angle):
  body = cursorStroke('M12 2.4 V21.6', c, 1.6, 3.4)
  for tip in ('M12 1.6 L8.7 5.9 H15.3 Z', 'M12 22.4 L8.7 18.1 H15.3 Z'):
    body += (f'<path d="{tip}" fill="{c["fg"]}" stroke="{c["bg"]}" '
             'stroke-width="1.1" stroke-linejoin="round"/>')
  return f'<g transform="rotate({angle} 12 12)">{body}</g>' if angle else body

def cursorSvg(body):
  return ('<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" '
          'viewBox="0 0 24 24" fill="none">' + body + '</svg>')

CURSOR_DEFS = [
  ('left_ptr', cursorArrow, 3.5, 2),
  ('left_ptr_watch', lambda c: cursorArrow(c) + cursorSpinner(c), 3.5, 2),
  ('watch', cursorWatch, 12, 12),
  ('text', cursorText, 12, 12),
  ('hand2', cursorHand, 11.9, 2),
  ('crosshair', cursorCrosshair, 12, 12),
  ('help', cursorHelp, 12, 12),
  ('context-menu', cursorContextMenu, 4, 4),
  ('move', cursorMove, 12, 12),
  ('not-allowed', cursorNotAllowed, 12, 12),
  ('copy', cursorCopy, 4.5, 4.5),
  ('alias', cursorAlias, 12, 12),
  ('zoom-in', lambda c: cursorZoom(c, True), 10.6, 10.6),
  ('zoom-out', lambda c: cursorZoom(c, False), 10.6, 10.6),
  ('ns-resize', lambda c: cursorResize(c, 0), 12, 12),
  ('ew-resize', lambda c: cursorResize(c, 90), 12, 12),
  ('nesw-resize', lambda c: cursorResize(c, 45), 12, 12),
  ('nwse-resize', lambda c: cursorResize(c, 135), 12, 12),
]

def readPng(path):
  data = Path(path).read_bytes()
  if data[:8] != b'\x89PNG\r\n\x1a\n':
    raise SystemExit(f'cursors: {path} is not a PNG')
  pos = 8
  idat = bytearray()
  width = height = bitDepth = colorType = interlace = None
  while pos + 8 <= len(data):
    length = struct.unpack('>I', data[pos:pos + 4])[0]
    kind = data[pos + 4:pos + 8]
    chunk = data[pos + 8:pos + 8 + length]
    pos += 12 + length
    if kind == b'IHDR':
      width, height, bitDepth, colorType, _, _, interlace = struct.unpack('>IIBBBBB', chunk)
    elif kind == b'IDAT':
      idat += chunk
    elif kind == b'IEND':
      break
  if bitDepth != 8 or colorType not in (2, 6) or interlace != 0:
    raise SystemExit(f'cursors: {path} must be 8-bit RGB or RGBA, non-interlaced')
  bpp = 4 if colorType == 6 else 3
  stride = width * bpp
  raw = zlib.decompress(bytes(idat))
  rows = []
  previous = bytearray(stride)
  offset = 0
  for _ in range(height):
    filterType = raw[offset]
    offset += 1
    line = bytearray(raw[offset:offset + stride])
    offset += stride
    if filterType == 1:
      for i in range(bpp, stride):
        line[i] = (line[i] + line[i - bpp]) & 255
    elif filterType == 2:
      for i in range(stride):
        line[i] = (line[i] + previous[i]) & 255
    elif filterType == 3:
      for i in range(stride):
        left = line[i - bpp] if i >= bpp else 0
        line[i] = (line[i] + ((left + previous[i]) >> 1)) & 255
    elif filterType == 4:
      for i in range(stride):
        a = line[i - bpp] if i >= bpp else 0
        b = previous[i]
        cc = previous[i - bpp] if i >= bpp else 0
        p = a + b - cc
        pa, pb, pc = abs(p - a), abs(p - b), abs(p - cc)
        pred = a if pa <= pb and pa <= pc else (b if pb <= pc else cc)
        line[i] = (line[i] + pred) & 255
    elif filterType != 0:
      raise SystemExit(f'cursors: unsupported PNG filter {filterType}')
    rows.append(line)
    previous = line
  return width, height, bpp, rows

def xcursorPixels(width, height, bpp, rows):
  out = bytearray(width * height * 4)
  index = 0
  for y in range(height):
    row = rows[y]
    for x in range(width):
      src = x * bpp
      if bpp == 4:
        r, g, b, a = row[src], row[src + 1], row[src + 2], row[src + 3]
      else:
        r, g, b, a = row[src], row[src + 1], row[src + 2], 255
      if a == 0:
        packed = 0
      else:
        packed = ((a << 24) | (((r * a + 127) // 255) << 16) |
                  (((g * a + 127) // 255) << 8) | ((b * a + 127) // 255))
      struct.pack_into('<I', out, index, packed)
      index += 4
  return bytes(out)

def writeXcursor(path, images):
  toc = bytearray()
  chunks = bytearray()
  position = 16 + 12 * len(images)
  for nominal, width, height, xhot, yhot, pixels in images:
    toc += struct.pack('<III', 0xFFFD0002, nominal, position)
    chunk = struct.pack('<IIIIIIIII', 36, 0xFFFD0002, nominal, 1,
                        width, height, xhot, yhot, 0) + pixels
    chunks += chunk
    position += len(chunk)
  header = struct.pack('<4sIII', b'Xcur', 16, 0x00010000, len(images))
  Path(path).write_bytes(header + bytes(toc) + bytes(chunks))

def generateCursors(p, themeRoot):
  if not shutil.which('rsvg-convert'):
    raise SystemExit('cursors: rsvg-convert is required to render the cursor theme')
  c = p['roleColors']
  cursorDir = Path(themeRoot) / 'icons' / ICON_THEME / 'cursors'
  if cursorDir.exists():
    shutil.rmtree(cursorDir)
  work = Path(tempfile.mkdtemp(prefix='sand-cursors-'))
  try:
    for name, build, hotX, hotY in CURSOR_DEFS:
      svgPath = ensure(work / f'{name}.svg')
      svgPath.write_text(cursorSvg(build(c)))
      images = []
      for size in CURSOR_SIZES:
        pngPath = work / f'{name}-{size}.png'
        result = subprocess.run(
          ['rsvg-convert', '-w', str(size), '-h', str(size),
           '-o', str(pngPath), str(svgPath)],
          stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        if result.returncode != 0:
          raise SystemExit(f'cursors: rsvg-convert failed for {name}: '
                           + result.stderr.decode(errors='replace').strip())
        width, height, bpp, rows = readPng(pngPath)
        pixels = xcursorPixels(width, height, bpp, rows)
        xhot = clamp(int(round(hotX * size / 24)), 0, width - 1)
        yhot = clamp(int(round(hotY * size / 24)), 0, height - 1)
        images.append((size, width, height, xhot, yhot, pixels))
      target = ensure(cursorDir / name)
      writeXcursor(target, images)
      print(f'cursor {name}')
  finally:
    shutil.rmtree(work, ignore_errors=True)
  print(f'cursors: {len(CURSOR_DEFS)} shapes in {cursorDir}')

def installCursorAliases(cursorDir):
  cursorDir = Path(cursorDir)
  if not cursorDir.is_dir():
    return
  count = 0
  for alias, target in CURSOR_ALIASES.items():
    if alias == target:
      continue
    link = cursorDir / alias
    if link.is_symlink() or link.exists():
      link.unlink()
    os.symlink(target, link)
    count += 1
  print(f'cursors: {count} aliases in {cursorDir}')

def generate(palettePath, home, outDir=None):
  p = loadPalette(palettePath)
  home = Path(home)
  cfg = home / '.config'
  local = home / '.local/share'
  themeRoot = outDir or Path.cwd() / 'generated-theme'
  themeRoot = Path(themeRoot)

  writeFile(themeRoot / 'palette.lua', paletteLua(p))
  writeFile(themeRoot / 'charawc-palette.lua', charawcPaletteLua(p))
  writeFile(themeRoot / 'gtk-3.0/settings.ini', gtkSettings())
  writeFile(themeRoot / 'gtk-3.0/gtk.css', gtkCss(p))
  writeFile(themeRoot / 'gtk-4.0/settings.ini', gtkSettings())
  writeFile(themeRoot / 'gtk-4.0/gtk.css', gtk4Css(p))
  writeFile(themeRoot / 'Kvantum/Sand/Sand.kvconfig', kvantumConfig(p))
  writeFile(themeRoot / 'Kvantum/Sand/Sand.svg', '<svg xmlns="http://www.w3.org/2000/svg" width="1" height="1"/>\n')
  writeFile(themeRoot / 'Kvantum/kvantum.kvconfig', kvantumKvconfig())
  writeFile(themeRoot / 'qt5ct/qt5ct.conf', qtConf(p))
  writeFile(themeRoot / 'qt6ct/qt6ct.conf', qtConf(p))
  writeFile(themeRoot / 'fontconfig/fonts.conf', fontconfigXml())
  generateIcons(p, themeRoot)
  generateCursors(p, themeRoot)
  return p

def backupFile(path):
  target = Path(path)
  if target.exists():
    backup = target.with_name(target.name + '.bak')
    if not backup.exists() or backup.read_bytes() != target.read_bytes():
      shutil.copy2(target, backup)
      print(f'backed up {target} -> {backup}')

def gsettingsCommands():
  return [
    ('color-scheme', 'prefer-dark'),
    ('gtk-theme', GTK_THEME),
    ('icon-theme', ICON_THEME),
    ('cursor-theme', CURSOR_THEME),
    ('cursor-size', str(CURSOR_SIZE)),
    ('font-name', f'{UI_FONT} {FONT_SIZE}'),
    ('monospace-font-name', f'{MONO_FONT} {FONT_SIZE}'),
  ]

def applyGsettings():
  if not shutil.which('gsettings'):
    print('gsettings: not installed, skipped')
    return
  if not os.environ.get('DBUS_SESSION_BUS_ADDRESS'):
    print('gsettings: no session bus, skipped')
    return
  for key, value in gsettingsCommands():
    result = subprocess.run(
      ['gsettings', 'set', 'org.gnome.desktop.interface', key, value],
      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if result.returncode == 0:
      print(f'gsettings: {key}={value}')
    else:
      print(f'gsettings: could not set {key}')

def applyFlatpak():
  if not shutil.which('flatpak'):
    print('flatpak: not installed, skipped')
    return
  paths = [
    'xdg-config/gtk-3.0:ro',
    'xdg-config/gtk-4.0:ro',
    'xdg-config/Kvantum:ro',
    'xdg-data/icons:ro',
    'xdg-data/themes:ro',
  ]
  result = subprocess.run(
    ['flatpak', 'override', '--user'] + [f'--filesystem={p}' for p in paths],
    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
  if result.returncode == 0:
    print('flatpak: theme paths granted read-only')
  else:
    print('flatpak: override failed')

def updateIconCache(directory):
  for tool in ('gtk-update-icon-cache', 'gtk4-update-icon-cache'):
    if not shutil.which(tool):
      continue
    result = subprocess.run(
      [tool, '-f', '-t', '--quiet', str(directory)],
      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if result.returncode == 0:
      print(f'icons: {tool} cached {directory}')
    else:
      print(f'icons: {tool} failed for {directory}')

def installTree(src, dest):
  src = Path(src)
  dest = Path(dest)
  if not src.is_dir():
    raise SystemExit(f'icons: {src} is missing; run genTheme.py before installing')
  if dest.exists():
    shutil.rmtree(dest)
  shutil.copytree(src, dest)
  print(f'installed {dest}')
  updateIconCache(dest)

def checkIconBase():
  roots = [Path.home() / '.local/share/icons', Path('/usr/share/icons')]
  for root in roots:
    if (root / ICON_BASE_THEME / 'index.theme').is_file():
      print(f'icons: base theme {ICON_BASE_THEME} found')
      return
  print(f'icons: {ICON_BASE_THEME} is not installed; sand falls back to hicolor')

def checkPortal():
  if shutil.which('xdg-desktop-portal-gtk') or Path('/usr/lib/xdg-desktop-portal-gtk').exists():
    print('portals: xdg-desktop-portal-gtk found')
  else:
    print('portals: install xdg-desktop-portal-gtk for dark Flatpak dialogs')


def install(palettePath, home, outDir='generated-theme'):
  p = generate(palettePath, home, outDir)
  home = Path(home)
  cfg = home / '.config'
  local = home / '.local/share'
  src = Path(outDir)
  mappings = [
    (src / 'gtk-3.0/settings.ini', cfg / 'gtk-3.0/settings.ini'),
    (src / 'gtk-3.0/gtk.css', cfg / 'gtk-3.0/gtk.css'),
    (src / 'gtk-4.0/settings.ini', cfg / 'gtk-4.0/settings.ini'),
    (src / 'gtk-4.0/gtk.css', cfg / 'gtk-4.0/gtk.css'),
    (src / 'Kvantum/Sand/Sand.kvconfig', cfg / 'Kvantum/Sand/Sand.kvconfig'),
    (src / 'Kvantum/Sand/Sand.svg', cfg / 'Kvantum/Sand/Sand.svg'),
    (src / 'Kvantum/kvantum.kvconfig', cfg / 'Kvantum/kvantum.kvconfig'),
    (src / 'qt5ct/qt5ct.conf', cfg / 'qt5ct/qt5ct.conf'),
    (src / 'qt6ct/qt6ct.conf', cfg / 'qt6ct/qt6ct.conf'),
    (src / 'fontconfig/fonts.conf', cfg / 'fontconfig/fonts.conf'),
    (src / 'palette.lua', cfg / 'charawc/palette.lua'),
    (src / 'charawc-palette.lua', cfg / 'charawc/theme-palette.lua'),
  ]
  for s, d in mappings:
    ensure(d)
    backupFile(d)
    temporary = Path(str(d) + '.tmp')
    temporary.write_text(s.read_text())
    os.replace(temporary, d)
    print(f'installed {d}')
  installTree(src / 'icons' / ICON_THEME, local / 'icons' / ICON_THEME)
  installCursorAliases(local / 'icons' / ICON_THEME / 'cursors')
  if Path(home).expanduser().resolve() == Path.home().resolve():
    applyGsettings()
    applyFlatpak()
  checkIconBase()
  checkPortal()
  print('done')

def main():
  parser = argparse.ArgumentParser()
  parser.add_argument('--palette', default='palette.json')
  parser.add_argument('--home', default=os.path.expanduser('~'))
  parser.add_argument('--out', default='generated-theme')
  parser.add_argument('--install', action='store_true')
  args = parser.parse_args()
  if args.install:
    install(args.palette, args.home, args.out)
  else:
    generate(args.palette, args.home, args.out)

if __name__ == '__main__':
  main()
