/* Launcher design tokens are centralized here so every view and repeated row shares the same palette. */
.launcher-root {
    --hub-main: #1E1E1E;
    --hub-sidebar: #252526;
    --hub-control: #2D2D2D;
    --hub-hover: #333333;
    --hub-nav-selected: #383838;
    --hub-selected: #1C3042;
    --hub-badge: #46484A;
    --hub-border: #383838;
    --hub-text: #E4E4E4;
    --hub-secondary: #B0B0B0;
    --hub-muted: #666666;
    --hub-accent: #168CE0;
    --hub-accent-hover: #2798E8;
    --hub-accent-pressed: #0F72B9;
    --hub-accent-disabled: #2F5066;
    --hub-accent-disabled-border: #3A5E75;
    --hub-success: #4CAF70;
    --hub-warning: #D7A65B;
    --hub-error: #E05C5C;
    --hub-pressed: #172A39;
    --hub-space-1: 4;
    --hub-space-2: 8;
    --hub-space-3: 12;
    --hub-space-4: 16;
    --hub-space-5: 20;
    --hub-space-6: 24;
    --hub-space-8: 32;
    --hub-space-tight: 2;
    --hub-space-mini: 3;
    --hub-space-1-5: 6;
    --hub-space-2-5: 10;
    --hub-radius-control: 8;
    --hub-radius-card: 8;
    --hub-radius-navigation: 8;
    --hub-radius-panel: 8;
    --hub-radius-subtle: 8;
    --hub-radius-template-icon: 7;
    --hub-radius-badge: 11;
    --hub-font-caption: 13;
    --hub-font-small: 14;
    --hub-font-body: 16;
    --hub-font-control: 17;
    --hub-font-section: 22;
    --hub-font-page: 32;
    --hub-font-tiny: 12;
    --hub-font-label: 15;
    --hub-font-brand: 20;
    --hub-font-empty: 22;
    --hub-font-wizard-title: 30;
    --hub-control-height: 40;
    --hub-button-height: 44;
    --hub-page-header-height: 124;
    --hub-toolbar-height: 64;
    --hub-list-header-height: 52;
    --hub-sidebar-width: 264;
    --hub-sidebar-brand-height: 112;
    --hub-statusbar-height: 58;
    --hub-project-row-height: 72;
    --hub-install-row-height: 76;
    --hub-template-card-height: 104;
    --hub-icon-small: 18;
    --hub-icon-nav: 22;
    --hub-icon-control: 20;
    --hub-icon-row: 26;
    --hub-icon-brand: 48;
    --hub-icon-empty: 48;
    --hub-panel-padding: 16;
}

Button {
    border-radius: var(--hub-radius-control);
}

.launcher-root {
    flex-direction: column;
    align-items: stretch;
    background-color: var(--hub-main);
    color: var(--hub-text);
    opacity: 1;
}

.hub-work-area {
    flex-direction: row;
    align-items: stretch;
    flex-grow: 1;
    flex-shrink: 1;
    background-color: var(--hub-main);
}

.hub-sidebar {
    flex-direction: column;
    align-items: stretch;
    width: var(--hub-sidebar-width);
    flex-shrink: 0;
    background-color: var(--hub-sidebar);
}

.hub-sidebar-brand {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-3);
    height: var(--hub-sidebar-brand-height);
    padding: var(--hub-space-4) var(--hub-space-4) var(--hub-space-4) var(--hub-space-8);
    background-color: var(--hub-sidebar);
}

.hub-sidebar-logo {
    width: var(--hub-icon-brand);
    height: var(--hub-icon-brand);
}

.hub-sidebar-brand-copy {
    flex-direction: column;
    flex-grow: 1;
    gap: var(--hub-space-tight);
}

.hub-sidebar-title {
    height: 26;
    font-size: var(--hub-font-brand);
    font-style: bold;
    color: var(--hub-text);
}

.hub-sidebar-version {
    height: 18;
    font-size: var(--hub-font-caption);
    color: var(--hub-secondary);
}

.hub-sidebar-divider {
    height: 1;
    background-color: var(--hub-border);
}

.hub-navigation {
    flex-direction: column;
    align-items: stretch;
    flex-grow: 1;
    gap: var(--hub-space-2);
    padding: 24 18 24 24;
    background-color: var(--hub-sidebar);
}

.hub-nav-item {
    flex-direction: row;
    align-items: center;
    align-self: stretch;
    gap: var(--hub-space-3);
    height: 48;
    padding: 0 8;
    border-radius: var(--hub-radius-navigation);
    border: 0 solid #00000000;
    background-color: var(--hub-sidebar);
    color: var(--hub-secondary);
    cursor: pointer;
    focus-ring: none;
}

.hub-nav-item:hover {
    background-color: var(--hub-hover);
}

.hub-nav-item.selected {
    background-color: var(--hub-nav-selected);
    color: var(--hub-text);
}

.hub-nav-accent {
    width: 4;
    height: 30;
    background-color: #00000000;
}

.hub-nav-accent.selected {
    background-color: var(--hub-accent);
}

.hub-nav-icon {
    width: var(--hub-icon-nav);
    height: var(--hub-icon-nav);
}

.hub-nav-label {
    flex-grow: 1;
    height: 26;
    font-size: var(--hub-font-control);
    color: var(--hub-secondary);
}

.hub-nav-item.selected .hub-nav-label {
    color: var(--hub-text);
}

.hub-main-column {
    flex-direction: column;
    align-items: stretch;
    flex-grow: 1;
    flex-shrink: 1;
    background-color: var(--hub-main);
}

.hub-page-host {
    flex-direction: column;
    align-items: stretch;
    flex-grow: 1;
    flex-shrink: 1;
    background-color: var(--hub-main);
}

.hub-statusbar {
    flex-direction: row;
    align-items: center;
    justify-content: space-between;
    gap: var(--hub-space-3);
    height: var(--hub-statusbar-height);
    padding: 0 24 0 28;
    border-top: 1 solid var(--hub-border);
    background-color: var(--hub-main);
}

.hub-status-group {
    flex-direction: row;
    align-items: center;
    flex-grow: 1;
    gap: var(--hub-space-2);
}

.hub-status-icon {
    width: var(--hub-icon-small);
    height: var(--hub-icon-small);
}

.hub-status-text {
    flex-grow: 1;
    height: 20;
    font-size: var(--hub-font-body);
    color: var(--hub-secondary);
}

.hub-status-text.is-success {
    color: var(--hub-success);
}

.hub-status-text.is-warning {
    color: var(--hub-warning);
}

.hub-status-text.is-error {
    color: var(--hub-error);
}

.hub-status-version {
    width: 128;
    height: 20;
    font-size: var(--hub-font-caption);
    color: var(--hub-secondary);
    text-align: right;
}

/* Shared page rhythm and controls. */
.page-title {
    height: 36;
    font-size: var(--hub-font-page);
    font-style: bold;
    color: var(--hub-text);
}

.page-subtitle {
    height: 24;
    font-size: var(--hub-font-body);
    color: var(--hub-secondary);
}

.hub-button {
    flex-direction: row;
    align-items: center;
    justify-content: center;
    gap: var(--hub-space-2);
    height: var(--hub-button-height);
    padding: 0 var(--hub-space-3);
    border-radius: var(--hub-radius-card);
    border: 1 solid var(--hub-border);
    color: var(--hub-text);
    cursor: pointer;
}

.hub-button.secondary {
    background-color: var(--hub-control);
}

.hub-button.secondary:hover {
    background-color: var(--hub-hover);
}

.hub-button.primary {
    background-color: var(--hub-accent);
    border-color: var(--hub-accent);
}

.hub-button.primary:hover {
    background-color: var(--hub-accent-hover);
}

.hub-button.primary:pressed {
    background-color: var(--hub-accent-pressed);
    border-color: var(--hub-accent-pressed);
}

.hub-button:disabled {
    background-color: var(--hub-control);
    color: var(--hub-muted);
}

.hub-button:pressed,
.hub-icon-button:pressed,
.hub-nav-item:pressed,
.project-filter:pressed,
.template-category:pressed,
.new-project-advanced-toggle:pressed {
    background-color: var(--hub-pressed);
}

.hub-button:focused,
.hub-icon-button:focused,
.template-category:focused,
.new-project-advanced-toggle:focused {
    border-color: var(--hub-accent);
}

.hub-dropdown {
    flex-direction: row;
    align-items: center;
    align-self: stretch;
    min-width: 0;
    height: var(--hub-control-height);
    padding: 0 12;
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-control);
    background-color: var(--hub-control);
    color: var(--hub-text);
    font-size: var(--hub-font-control);
}

.hub-dropdown:hover { background-color: var(--hub-hover); }

.hub-text-field:focused,
.template-search:focused {
    border-color: var(--hub-accent);
}

.hub-icon-button:focused,
.project-filter:focused,
.project-column-header:focused,
.template-category:focused {
    background-color: var(--hub-hover);
}

.projects-search:focused,
.template-search:focused {
    background-color: var(--hub-hover);
}

.hub-button-icon {
    width: var(--hub-icon-control);
    height: var(--hub-icon-control);
    flex-shrink: 0;
}

.hub-button-label {
    flex-grow: 1;
    flex-shrink: 1;
    height: 24;
    font-size: var(--hub-font-control);
    color: var(--hub-text);
    text-align: center;
}

.hub-button-with-leading-icon { gap: var(--hub-space-2); }
.hub-button-leading-content { position: relative; flex-direction: row; align-items: center; justify-content: center; gap: 0; flex-shrink: 0; height: 24; }
.hub-button-leading-open { width: 100; }
.hub-button-leading-new { width: 134; }
.hub-button-leading-add { width: 134; }
.hub-button-leading-back { width: 100; }
.hub-leading-icon { position: absolute; left: 0; top: 2; flex-shrink: 0; }
.hub-leading-label { flex-grow: 1; flex-basis: 0; flex-shrink: 1; min-width: 0; text-align: center; }

.hub-icon-button {
    flex-direction: row;
    align-items: center;
    justify-content: center;
    width: 40;
    height: 40;
    padding: 0;
    border-radius: var(--hub-radius-card);
    border: 0 solid #00000000;
    background-color: var(--hub-main);
    cursor: pointer;
}

.hub-icon-button:hover {
    background-color: var(--hub-hover);
}

.hub-icon-button .hub-button-icon {
    width: var(--hub-icon-control);
    height: var(--hub-icon-control);
}

.projects-page {
    flex-direction: column;
    align-items: stretch;
    flex-grow: 1;
    flex-shrink: 1;
    background-color: var(--hub-main);
}

.projects-page .page-title { height: 38; font-size: 32; }
.projects-page .page-subtitle { font-size: 16; }

.projects-page-heading {
    flex-direction: column;
    flex-grow: 1;
    gap: var(--hub-space-mini);
}

.projects-page-actions {
    flex-direction: row;
    gap: var(--hub-space-2);
    margin-top: 9;
}

.project-header-open {
    width: 140;
}

.project-header-new {
    width: 180;
}

.projects-toolbar {
    flex-direction: row;
    align-items: center;
    justify-content: space-between;
    gap: var(--hub-space-2);
    flex-shrink: 0;
    height: var(--hub-toolbar-height);
    padding: 5 24;
    background-color: var(--hub-main);
}

.projects-page.is-compact .page-header,
.installs-page.is-compact .page-header,
.templates-page.is-compact .page-header,
.settings-page.is-compact .page-header {
    padding-left: var(--hub-space-4);
    padding-right: var(--hub-space-4);
}

.projects-page.is-compact .projects-toolbar {
    flex-direction: column;
    align-items: stretch;
    justify-content: center;
    height: 118;
    gap: var(--hub-space-1);
    padding: var(--hub-space-2) var(--hub-space-4);
}

.projects-page.is-compact .projects-toolbar-actions {
    min-width: 0;
    gap: var(--hub-space-2);
}

.projects-page.is-compact .projects-search-group {
    min-width: 120;
    flex-grow: 1;
}

.projects-filter-group {
    flex-direction: row;
    align-items: center;
    flex-shrink: 0;
    gap: var(--hub-space-2);
}

.project-filter {
    flex-direction: row;
    align-items: center;
    justify-content: center;
    gap: var(--hub-space-2-5);
    height: 54;
    padding: 0 8 0 12;
    border: 0 solid #00000000;
    background-color: var(--hub-main);
    position: relative;
    cursor: pointer;
}

.project-filter.selected {
    border-bottom: 2 solid var(--hub-accent);
}

.project-filter:focused {
    border: 0 solid #00000000;
    border-color: #00000000;
    border-bottom: 2 solid var(--hub-accent);
    background-color: var(--hub-main);
}

.project-filter:hover {
    background-color: var(--hub-hover);
}

#projects-filter-recent { width: 104; }
#projects-filter-all { width: 128; }
#projects-filter-starred { width: 112; }

.project-filter-label {
    flex-shrink: 0;
    height: 26;
    font-size: var(--hub-font-control);
    color: var(--hub-secondary);
}

#projects-filter-recent-label { width: 48; }
#projects-filter-all-label { width: 80; }
#projects-filter-starred-label { width: 48; }

.project-filter.selected .project-filter-label {
    color: var(--hub-text);
}

.project-filter-count {
    flex-direction: row;
    align-items: center;
    justify-content: center;
    width: 28;
    height: 24;
    border-radius: var(--hub-radius-badge);
    background-color: var(--hub-badge);
}

.project-filter-count-label {
    width: 28;
    height: 24;
    font-size: var(--hub-font-caption);
    color: var(--hub-text);
    text-align: center;
}

.project-filter-icon {
    width: 16;
    height: 16;
}

.projects-toolbar-actions {
    flex-direction: row;
    align-items: center;
    justify-content: flex-end;
    flex-grow: 1;
    flex-shrink: 1;
    min-width: 284;
    gap: var(--hub-space-5);
}

.projects-search-group {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-2);
    width: 360;
    min-width: 180;
    flex-shrink: 1;
    height: 44;
    padding: 0 12;
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-control);
    background-color: var(--hub-control);
}

.projects-search-icon {
    width: 22;
    height: 22;
}

.projects-search {
    flex-grow: 1;
    height: 40;
    border: 0 solid #00000000;
    border-radius: 0;
    background-color: #00000000;
    color: var(--hub-text);
    font-size: var(--hub-font-control);
}

.projects-view-toggle {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-1);
    flex-shrink: 0;
}

.projects-view-toggle .project-view-button {
    width: 48;
    height: 48;
    flex-shrink: 0;
}

.project-view-button:focused {
    border-color: var(--hub-hover);
    background-color: var(--hub-hover);
}

.projects-view-toggle .project-view-button .hub-button-icon {
    width: 24;
    height: 24;
}

.project-view-button.selected {
    background-color: var(--hub-hover);
}

.projects-list-header {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-3);
    flex-shrink: 0;
    height: var(--hub-list-header-height);
    /* The header is a sibling of the table, so it has to carry the table's 24pt side margin
       plus the row's own 20/24pt padding to line its columns up with the cells below. */
    padding: 2 48 2 44;
    background-color: var(--hub-main);
}

.project-column-header {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-1-5);
    height: 48;
    border: 0 solid #00000000;
    background-color: var(--hub-main);
    cursor: pointer;
}

.project-column-header:focused {
    border-color: #00000000;
    background-color: var(--hub-main);
}

.project-column-header:hover {
    background-color: #222222;
}

.project-column-label {
    flex-shrink: 0;
    height: 24;
    font-size: var(--hub-font-body);
    color: var(--hub-secondary);
}

#projects-col-name-label { width: 52; }
#projects-col-editor-label { width: 92; }
#projects-col-modified-label { width: 60; }
#projects-col-path-label { width: 44; }

.project-sort-indicator {
    display: none;
    width: 16;
    height: 24;
    font-size: var(--hub-font-control);
    text-align: center;
    color: var(--hub-accent);
}

.project-sort-indicator.is-active {
    display: flex;
}

.project-column-name {
    flex-grow: 1.15;
    flex-basis: 0;
    min-width: 0;
    /* The row's name sits after its 48pt icon tile and 24pt gap; the header has no icon,
       so it reserves the same span to keep the two text columns on one line. */
    padding-left: 72;
}
.project-column-editor { width: 166; flex-shrink: 0; }
.project-column-editor-label { margin-left: 44; }
.project-column-modified { width: 160; flex-shrink: 0; }
.project-column-path { flex-grow: 0.85; flex-basis: 0; min-width: 0; }
/* The row ends with the 40pt more button; reserving the same span in the header keeps the
   flexible name/path columns the same width in both, so every later column starts aligned. */
.project-column-actions { width: 40; flex-shrink: 0; }

.projects-empty-state {
    display: none;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    flex-grow: 1;
    gap: var(--hub-space-2-5);
    padding: 24 32;
}

.projects-page.is-empty .projects-empty-state { display: flex; }
.projects-page.is-empty .projects-list { display: none; }

.empty-state-title {
    height: 32;
    font-size: var(--hub-font-empty);
    font-style: bold;
    color: var(--hub-text);
    text-align: center;
    align-self: stretch;
}

.empty-state-description {
    height: 42;
    font-size: var(--hub-font-label);
    color: var(--hub-secondary);
    text-align: center;
    align-self: stretch;
}

.projects-empty-actions {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-2);
}

.projects-empty-actions.hidden { display: none; }
.empty-state-open { width: 210; }
.empty-state-new { width: 150; }

.projects-list {
    flex-grow: 1;
    flex-shrink: 1;
    align-items: stretch;
    border: 0 solid #00000000;
    background-color: #00000000;
}

.projects-table {
    margin: 9 24;
}

.projects-grid {
    align-items: stretch;
}

.projects-items {
    flex-direction: column;
    align-items: stretch;
    gap: var(--hub-space-2);
    padding: 9 24;
}

.projects-items.is-grid {
    flex-direction: row;
    flex-wrap: wrap;
    align-content: flex-start;
    gap: var(--hub-space-3);
    padding: 8 24;
}

.projects-page.is-grid .projects-list-header { display: none; }

.project-row {
    position: relative;
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-3);
    height: var(--hub-project-row-height);
    padding: 4 24 4 20;
    border: 1 solid var(--hub-border);
    border-radius: 9;
    background-color: var(--hub-main);
    cursor: pointer;
}

.project-row:hover { background-color: var(--hub-hover); }
.project-row.selected { background-color: var(--hub-selected); }
.project-row.selected { border-left: 3 solid var(--hub-accent); }

.project-row-name-cell {
    flex-direction: row;
    align-items: center;
    gap: 24;
    flex-grow: 1.15;
    flex-basis: 0;
    min-width: 0;
    height: 60;
}

.project-row-icon-tile {
    flex-direction: row;
    align-items: center;
    justify-content: center;
    width: 48;
    height: 48;
    border-radius: var(--hub-radius-navigation);
    background-color: var(--hub-control);
}

.project-row-icon { width: 28; height: 28; }

.project-row-details {
    flex-direction: column;
    justify-content: center;
    flex-grow: 1;
    min-width: 0;
    gap: var(--hub-space-tight);
}

.project-row-name {
    height: 24;
    min-width: 0;
    font-size: 18;
    color: var(--hub-text);
    white-space: nowrap;
    text-overflow: ellipsis;
}

.project-row-status {
    display: none;
    height: 20;
    font-size: var(--hub-font-caption);
    color: var(--hub-warning);
}

.project-row.invalid .project-row-status { display: flex; }

.project-row-editor-cell {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-2);
    width: 166;
    flex-shrink: 0;
    height: 60;
}

.project-row-favorite {
    flex-direction: row;
    align-items: center;
    justify-content: center;
    width: 36;
    height: 36;
    border: 0 solid #00000000;
    background-color: #00000000;
}

.project-row-editor {
    flex-grow: 1;
    min-width: 0;
    height: 24;
    font-size: 15;
    color: var(--hub-secondary);
    white-space: nowrap;
    text-overflow: ellipsis;
}

.project-row-modified-cell {
    flex-direction: row;
    align-items: center;
    justify-content: flex-start;
    width: 160;
    flex-shrink: 0;
    height: 24;
}

.project-row-modified {
    height: 24;
    font-size: 16;
    color: var(--hub-secondary);
    white-space: nowrap;
}

.project-row-path-actions {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-3);
    flex-grow: 0.85;
    flex-basis: 0;
    min-width: 0;
    height: 60;
}

.project-row-path-cell {
    flex-direction: column;
    align-items: stretch;
    justify-content: center;
    flex-grow: 1;
    flex-basis: 0;
    min-width: 0;
    height: 60;
}

.project-row-path {
    height: 24;
    min-width: 0;
    font-size: 15;
    color: var(--hub-secondary);
    text-align: left;
    white-space: nowrap;
    text-overflow: ellipsis;
}

.project-row-more {
    flex-direction: row;
    align-items: center;
    justify-content: center;
    width: 40;
    flex-shrink: 0;
    height: 40;
    border: 0 solid #00000000;
    background-color: #00000000;
    cursor: pointer;
}

/* These controls use selection, hover and sort indicators instead of the generic
   keyboard focus rectangle. Keep it disabled in both focused and idle states. */
.project-filter,
.project-column-header,
.project-view-button,
.project-row-more,
.project-row {
    focus-ring: none;
}

.project-row-more:focused { border-color: #00000000; }

.project-row-more:hover {
    border-radius: var(--hub-radius-subtle);
    background-color: var(--hub-hover);
}

/* The project context menu is built by the shared context-menu builder; restyle it with the
   hub palette instead of the builder's editor defaults. Rows stay transparent until hovered,
   like the navigation items they sit next to. */
.context-menu {
    background-color: var(--hub-sidebar);
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-panel);
}

.context-menu-row {
    background-color: #00000000;
    border-radius: var(--hub-radius-control);
    color: var(--hub-text);
    focus-ring: none;
}

.context-menu-row:hover { background-color: var(--hub-hover); }
.context-menu-row:disabled { color: var(--hub-muted); }
.context-menu-separator { background-color: var(--hub-border); }

.project-card {
    flex-direction: column;
    align-items: stretch;
    gap: var(--hub-space-2);
    padding: 10 12;
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-subtle);
    background-color: var(--hub-main);
    cursor: pointer;
}

.project-card:hover { background-color: var(--hub-hover); }
.project-card.selected { background-color: var(--hub-selected); border-left: 3 solid var(--hub-accent); }
.project-card-heading { flex-direction: row; align-items: center; gap: var(--hub-space-2); height: 54; }
.project-card-icon-tile { flex-direction: row; align-items: center; justify-content: center; width: 44; height: 44; border-radius: var(--hub-radius-template-icon); background-color: var(--hub-control); }
.project-card-icon { width: 28; height: 28; flex-shrink: 0; }
.project-card-details { flex-direction: column; flex-grow: 1; flex-shrink: 1; min-width: 0; gap: var(--hub-space-tight); }
.project-card-name { height: 20; font-size: var(--hub-font-label); color: var(--hub-text); white-space: nowrap; text-overflow: ellipsis; }
.project-card-path { height: 20; font-size: var(--hub-font-tiny); color: var(--hub-secondary); white-space: nowrap; text-overflow: ellipsis; }
.project-card-footer { flex-direction: row; align-items: center; gap: var(--hub-space-1-5); height: 40; }
.project-card-metadata { flex-grow: 1; flex-shrink: 1; min-width: 0; height: 24; font-size: var(--hub-font-tiny); color: var(--hub-secondary); white-space: nowrap; text-overflow: ellipsis; }
.project-card-footer .project-row-favorite,
.project-card-footer .project-row-more { flex-shrink: 0; }

/* Shared page header used by Projects, Installs, Templates and Settings. */
.page-header {
    flex-direction: row;
    align-items: center;
    justify-content: space-between;
    flex-shrink: 0;
    height: var(--hub-page-header-height);
    padding: 10 24 10 28;
    background-color: var(--hub-main);
}

.page-heading {
    flex-direction: column;
    flex-grow: 1;
    gap: var(--hub-space-mini);
}

.installs-page,
.templates-page,
.settings-page,
.new-project-page {
    flex-direction: column;
    align-items: stretch;
    flex-grow: 1;
    flex-shrink: 1;
    background-color: var(--hub-main);
}

.installs-add-button { width: 160; }
.templates-new-project { width: 160; }

.installs-empty-state,
.templates-empty-state {
    display: none;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    flex-grow: 1;
    gap: var(--hub-space-3);
    padding: 24;
}

.installs-page.is-empty .installs-empty-state,
.templates-page.is-empty .templates-empty-state { display: flex; }

.installs-page.is-empty .installs-list-content,
.templates-page.is-empty .templates-list { display: none; }

.installs-empty-icon { width: 42; height: 42; }
.templates-empty-icon { width: var(--hub-icon-empty); height: var(--hub-icon-empty); }
.installs-empty-add { width: 146; }

.installs-list-content {
    flex-direction: column;
    flex-grow: 1;
    background-color: var(--hub-main);
}

.installs-list-header {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-3);
    flex-shrink: 0;
    height: var(--hub-list-header-height);
    padding: 2 13;
    background-color: var(--hub-main);
}

.install-col-icon-spacer { width: 28; flex-shrink: 0; }
.install-col-version { flex-grow: 1; flex-basis: 0; min-width: 0; height: 24; font-size: var(--hub-font-label); color: var(--hub-secondary); white-space: nowrap; text-overflow: ellipsis; }
.install-col-status { width: 154; flex-shrink: 0; height: 24; font-size: var(--hub-font-label); color: var(--hub-secondary); white-space: nowrap; text-overflow: ellipsis; }
.install-col-default { width: 96; flex-shrink: 0; height: 24; font-size: var(--hub-font-label); color: var(--hub-secondary); white-space: nowrap; text-overflow: ellipsis; }
.install-col-actions { width: 212; flex-shrink: 0; height: 24; font-size: var(--hub-font-label); color: var(--hub-secondary); white-space: nowrap; text-overflow: ellipsis; }

.installs-list,
.templates-list,
.settings-content,
.template-list,
.new-project-detail-scroll {
    flex-grow: 1;
    flex-shrink: 1;
    background-color: var(--hub-main);
}

.installs-items,
.templates-items,
.template-items {
    flex-direction: column;
    align-items: stretch;
    gap: var(--hub-space-2);
    padding: 8 0;
}

.install-row {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-3);
    height: var(--hub-install-row-height);
    padding: 8 12;
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-card);
    background-color: var(--hub-main);
}

.install-row:hover { background-color: var(--hub-hover); }
.install-row.is-invalid { border-left: 3 solid var(--hub-warning); }
.install-row-icon { width: 28; height: 28; }
.install-row-details { flex-direction: column; justify-content: center; flex-grow: 1; min-width: 0; gap: var(--hub-space-tight); }
.install-row-version { height: 24; font-size: var(--hub-font-body); color: var(--hub-text); white-space: nowrap; text-overflow: ellipsis; }
.install-row-path { height: 20; font-size: var(--hub-font-caption); color: var(--hub-secondary); white-space: nowrap; text-overflow: ellipsis; }
.install-row-status { width: 154; height: 24; font-size: var(--hub-font-small); color: var(--hub-success); }
.install-row.is-invalid .install-row-status { color: var(--hub-warning); }
.install-row-default { width: 96; height: 24; font-size: var(--hub-font-small); color: var(--hub-accent); }
.install-row-folder { width: 108; height: 36; }
.install-row-more { width: 92; height: 36; }
.install-row-action-icon { display: none; width: var(--hub-icon-small); height: var(--hub-icon-small); }

.installs-page.is-compact .install-col-status,
.installs-page.is-compact .install-row-status { width: 110; }
.installs-page.is-compact .install-col-default,
.installs-page.is-compact .install-row-default { width: 72; }
.installs-page.is-compact .install-col-actions { width: 84; }
.installs-page.is-compact .install-row-folder,
.installs-page.is-compact .install-row-more { width: 36; padding: 0; }
.installs-page.is-compact .install-row-action-icon { display: flex; }
.installs-page.is-compact .install-row-folder-label,
.installs-page.is-compact .install-row-more-label { display: none; }
.installs-page.is-compact .install-col-actions { opacity: 0; }
.installs-page.is-compact .install-row-details { min-width: 120; }

.install-row-menu {
    flex-direction: row;
    align-items: center;
    flex-wrap: wrap;
    gap: var(--hub-space-2);
    min-height: 44;
    padding: 6 12;
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-control);
    background-color: var(--hub-control);
}

.install-action-set-default { width: 138; height: 36; }
.install-action-relocate { width: 148; height: 36; }
.install-action-remove { width: 168; height: 36; }
.install-remove-note { flex-grow: 1; min-width: 160; height: 24; font-size: var(--hub-font-caption); color: var(--hub-secondary); }

.templates-list { flex-direction: column; align-self: stretch; flex-grow: 1; align-items: stretch; border: 0 solid #00000000; }
.templates-items { flex-direction: column; align-self: stretch; flex-grow: 1; align-items: stretch; padding: var(--hub-space-2) var(--hub-space-6); }
.templates-page .template-card {
    flex-direction: row;
    align-items: center;
    align-self: stretch;
    flex-shrink: 0;
    gap: var(--hub-space-4);
    height: var(--hub-template-card-height);
    padding: 12 16;
    margin: 0 0 8 0;
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-card);
    background-color: var(--hub-control);
    cursor: pointer;
}

.template-card:hover { background-color: var(--hub-hover); }
.template-card.selected { background-color: var(--hub-selected); border-color: var(--hub-accent); }
.template-card-icon-tile { flex-direction: row; align-items: center; justify-content: center; width: 48; height: 48; border-radius: var(--hub-radius-template-icon); background-color: #00000000; }
.template-card-icon { width: 40; height: 40; }
.template-card-details { flex-direction: column; justify-content: center; flex-grow: 1; min-width: 0; gap: var(--hub-space-tight); }
.template-card-name { height: 24; font-size: var(--hub-font-control); color: var(--hub-text); }
.template-card-category { height: 20; font-size: var(--hub-font-small); color: var(--hub-secondary); }
.template-card-description { height: 20; font-size: var(--hub-font-caption); color: var(--hub-secondary); white-space: nowrap; text-overflow: ellipsis; }

.settings-content { flex-grow: 1; align-self: stretch; min-width: 0; }
.settings-sections { flex-direction: column; align-items: stretch; align-self: stretch; flex-grow: 1; min-width: 0; gap: var(--hub-space-4); padding: 0 var(--hub-space-6) var(--hub-space-6) 28; }
.settings-section {
    flex-direction: column;
    align-items: stretch;
    align-self: stretch;
    flex-shrink: 0;
    min-width: 0;
    gap: var(--hub-space-3);
    padding: var(--hub-panel-padding);
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-panel);
    background-color: var(--hub-sidebar);
}

.settings-section-title { height: 24; font-size: var(--hub-font-control); color: var(--hub-text); }
.settings-warning { display: none; height: 24; font-size: var(--hub-font-label); color: var(--hub-warning); }
.settings-warning.is-visible { display: flex; }
.settings-editor-dropdown { align-self: stretch; min-width: 0; }
.settings-go-installs { width: 142; }
.settings-data-path { align-self: stretch; min-width: 0; height: 24; font-size: var(--hub-font-small); color: var(--hub-secondary); white-space: nowrap; text-overflow: ellipsis; }
.settings-open-data { width: 152; }
.settings-version-value { height: 22; font-size: var(--hub-font-label); color: var(--hub-secondary); }

.settings-sections { min-width: 0; }

.settings-page.is-compact .settings-sections { gap: var(--hub-space-3); padding: 0 var(--hub-space-4) var(--hub-space-4); }
.templates-page.is-compact .templates-items { padding-left: var(--hub-space-4); padding-right: var(--hub-space-4); }

.new-project-page-header {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-6);
    flex-shrink: 0;
    height: 84;
    padding: 8 32;
    background-color: var(--hub-main);
}

.new-project-back { width: 126; height: 40; }
.new-project-back > .hub-button-icon { top: 10; }
.new-project-header-divider { width: 1; height: 44; background-color: var(--hub-border); }
.new-project-page-title { height: 34; font-size: var(--hub-font-wizard-title); font-style: bold; color: var(--hub-text); }
.new-project-body {
    flex-direction: row;
    align-items: stretch;
    flex-grow: 1;
    flex-shrink: 1;
    min-height: 0;
    gap: var(--hub-space-5);
    padding: var(--hub-space-3) var(--hub-space-5) var(--hub-space-6);
    background-color: var(--hub-main);
}

.wizard-panel {
    flex-direction: column;
    align-items: stretch;
    flex-grow: 1;
    min-height: 0;
    min-width: 0;
    padding: var(--hub-panel-padding);
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-panel);
    background-color: var(--hub-sidebar);
}

.template-column { flex-grow: 46; flex-shrink: 1; flex-basis: 0; }
.project-details { flex-grow: 54; flex-shrink: 1; flex-basis: 0; }
.template-category-bar { flex-direction: row; align-items: center; gap: var(--hub-space-2); flex-shrink: 0; height: 44; }
.template-category { flex-direction: row; align-items: center; flex-grow: 0; flex-shrink: 0; width: 112; height: 44; padding: 0 var(--hub-space-5); border-radius: var(--hub-radius-control); border: 0 solid #00000000; background-color: var(--hub-control); color: var(--hub-secondary); cursor: pointer; focus-ring: none; }
.template-category.is-all-category { width: 160; }
.template-category:hover { background-color: var(--hub-hover); color: var(--hub-text); }
.template-category.selected { border-bottom: 2 solid var(--hub-accent); background-color: var(--hub-selected); color: var(--hub-text); }
.template-category:focused { border-color: #00000000; background-color: var(--hub-control); }
.template-category.selected:focused { border-bottom: 2 solid var(--hub-accent); background-color: var(--hub-selected); }
.template-category-label { flex-grow: 1; flex-shrink: 1; min-width: 0; height: 24; font-size: var(--hub-font-body); color: var(--hub-secondary); text-align: center; }
.template-search-group { flex-direction: row; align-items: center; gap: var(--hub-space-2); flex-shrink: 0; height: var(--hub-control-height); margin-top: var(--hub-space-4); padding: 0 12; border: 1 solid var(--hub-border); border-radius: var(--hub-radius-control); background-color: var(--hub-control); }
.template-search { flex-grow: 1; height: 36; border: 0 solid #00000000; background-color: #00000000; color: var(--hub-text); font-size: var(--hub-font-control); }
.template-scroll-region,
.new-project-detail-region { flex-direction: row; flex-grow: 1; flex-shrink: 1; flex-basis: 0; align-items: stretch; min-width: 0; min-height: 0; }
.template-scroll-region { margin-top: 18; }
.template-list { flex-direction: column; flex-grow: 1; flex-shrink: 1; flex-basis: 0; align-items: stretch; min-width: 0; min-height: 0; border: 0 solid #00000000; background-color: var(--hub-sidebar); }
.wizard-scrollbar { width: 10; flex-shrink: 0; align-self: stretch; margin-left: 6; color: var(--hub-secondary); opacity: 0.9; }
.template-items { flex-direction: column; align-self: stretch; flex-grow: 1; align-items: stretch; padding: 0; }
.template-list-empty { display: none; height: 36; font-size: var(--hub-font-label); color: var(--hub-secondary); }
.template-list-empty.is-visible { display: flex; }
.new-project-page .template-card {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-4);
    height: 76;
    padding: 8 12;
    margin-bottom: 8;
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-template-icon);
    background-color: var(--hub-control);
    cursor: pointer;
}

.new-project-page .template-card:hover { background-color: var(--hub-hover); }
.new-project-page .template-card.selected { background-color: var(--hub-selected); border-color: var(--hub-accent); }
.new-project-page .template-card-description { display: none; }
.project-details { min-height: 0; padding: 16; background-color: var(--hub-main); }
.new-project-detail-scroll { flex-grow: 1; flex-shrink: 1; flex-basis: 0; align-items: stretch; min-width: 0; min-height: 0; background-color: #00000000; }
.new-project-detail-content { flex-direction: column; align-items: stretch; gap: var(--hub-space-2); padding: 2 0; }
.selected-template-heading { flex-direction: row; align-items: center; gap: var(--hub-space-4); height: 64; }
.selected-template-icon { width: 52; height: 52; }
.selected-template-copy { flex-direction: column; align-items: stretch; justify-content: center; flex-grow: 1; gap: var(--hub-space-tight); }
.selected-template-name { height: 26; font-size: var(--hub-font-section); font-style: bold; color: var(--hub-text); }
.selected-template-category { height: 22; font-size: var(--hub-font-body); color: var(--hub-secondary); }
.selected-template-description { min-height: 32; font-size: var(--hub-font-label); color: var(--hub-secondary); }
.new-project-detail-divider { height: 1; margin: 8 0; background-color: var(--hub-border); }
.new-project-no-editor-warning {
    flex-direction: row;
    align-items: center;
    gap: var(--hub-space-3);
    min-height: 86;
    padding: 10 14;
    border: 1 solid var(--hub-warning);
    border-radius: var(--hub-radius-card);
    background-color: #2D271D;
}

.new-project-no-editor-icon { width: 26; height: 26; }
.new-project-warning-divider { width: 1; height: 42; background-color: var(--hub-warning); }
.new-project-no-editor-copy { flex-direction: column; align-items: stretch; justify-content: center; flex-grow: 1; flex-shrink: 1; min-width: 0; gap: var(--hub-space-1); }
.new-project-no-editor-title { height: 22; font-size: var(--hub-font-control); color: var(--hub-warning); }
.new-project-no-editor-body { min-height: 32; font-size: var(--hub-font-small); color: var(--hub-secondary); white-space: normal; }
.new-project-go-installs { width: 112; height: 38; flex-shrink: 0; border: 1 solid var(--hub-accent); }
.form-label { height: 20; font-size: var(--hub-font-body); color: var(--hub-text); }
.hub-text-field { height: 38; padding: 0 10; border: 1 solid var(--hub-border); border-radius: var(--hub-radius-control); background-color: var(--hub-control); color: var(--hub-text); font-size: var(--hub-font-control); }
.new-project-location-row { flex-direction: row; align-items: center; gap: var(--hub-space-2); height: 38; }
.location-field { flex-grow: 1; flex-shrink: 1; flex-basis: 0; min-width: 0; }
.browse-button { width: 96; height: 38; flex-shrink: 0; }
.form-hint { min-height: 20; font-size: var(--hub-font-caption); color: var(--hub-secondary); }
.new-project-editor-dropdown { height: 38; }
.template-compatibility { margin-bottom: 4; }
.new-project-validation { display: none; min-height: 28; font-size: var(--hub-font-caption); color: var(--hub-warning); }
.new-project-validation.is-visible { display: flex; }
.new-project-validation.is-error { color: var(--hub-error); }
.new-project-advanced-toggle {
    flex-direction: row;
    align-items: center;
    justify-content: flex-start;
    gap: var(--hub-space-3);
    flex-shrink: 0;
    height: 48;
    padding: 0 14;
    border: 1 solid var(--hub-border);
    border-radius: var(--hub-radius-subtle);
    background-color: var(--hub-control);
    cursor: pointer;
}

.new-project-advanced-toggle:hover { background-color: var(--hub-hover); }
.new-project-advanced-chevron { flex-direction: row; align-items: center; justify-content: center; width: 18; height: 24; }
.advanced-label { flex-grow: 1; text-align: left; }
.new-project-advanced-fields { display: none; flex-direction: column; align-items: stretch; gap: var(--hub-space-2); padding-top: 4; }
.new-project-page.is-advanced .new-project-advanced-fields { display: flex; }
.resolution-fields { flex-direction: row; align-items: stretch; align-self: stretch; min-width: 0; gap: var(--hub-space-2); }
.resolution-fields .hub-text-field { flex-grow: 1; flex-shrink: 1; flex-basis: 0; min-width: 0; }
.advanced-option { align-self: stretch; min-width: 0; height: 40; flex-direction: row; justify-content: flex-start; padding: 0 12; }
.advanced-option .hub-button-label { text-align: left; }
.advanced-option.is-on { border-color: var(--hub-accent); background-color: var(--hub-selected); }
.new-project-footer-actions { flex-direction: row; align-items: center; justify-content: flex-end; flex-shrink: 0; gap: var(--hub-space-3); height: 58; margin-top: 8; }

.new-project-page .editor-hint { display: none; }
.new-project-page.is-short .new-project-detail-content { gap: 7; }
.new-project-page.is-short .selected-template-heading { height: 60; }
.new-project-page.is-short .selected-template-description { height: 24; min-height: 24; }
.new-project-page.is-short .new-project-detail-divider { margin: 6 0; }
.new-project-page.is-short .form-hint { min-height: 18; }
.new-project-page.is-short .hub-text-field,
.new-project-page.is-short .new-project-editor-dropdown,
.new-project-page.is-short .new-project-location-row,
.new-project-page.is-short .browse-button { height: 36; }
.new-project-cancel { width: 128; height: 44; }
.new-project-create { width: 184; height: 44; }
.new-project-create:disabled { background-color: var(--hub-accent-disabled); border-color: var(--hub-accent-disabled-border); color: var(--hub-secondary); }
.new-project-create.is-disabled { background-color: var(--hub-accent-disabled); border-color: var(--hub-accent-disabled-border); color: var(--hub-secondary); }

.new-project-page.is-compact .new-project-body { flex-direction: column; gap: var(--hub-space-3); }
.new-project-page.is-compact .template-column { flex-grow: 0; flex-basis: 224; min-height: 200; }
.new-project-page.is-compact .project-details { flex-grow: 1; flex-basis: 0; }
.new-project-page.is-compact .new-project-page-header { padding-left: var(--hub-space-4); padding-right: var(--hub-space-4); }

.template-list-empty {
    align-self: stretch;
    flex-shrink: 0;
    align-items: center;
    justify-content: center;
    height: 44;
    margin: 8 0;
    text-align: center;
}
.template-category-label { white-space: nowrap; text-overflow: ellipsis; }
.new-project-page.is-short .project-details { padding: 12; }
.new-project-page.is-short .new-project-no-editor-warning { min-height: 72; padding: 8 10; }
.new-project-page.is-short .new-project-no-editor-body { min-height: 20; }
.new-project-page.is-short .new-project-footer-actions { height: 50; margin-top: 4; }
.new-project-page.is-short .new-project-cancel,
.new-project-page.is-short .new-project-create { height: 40; }
.new-project-page.is-compact .template-category { flex-grow: 1; flex-basis: 0; width: 0; min-width: 0; padding-left: 8; padding-right: 8; }

.hidden { display: none; }
