Panel.editor-surface.asset-browser {
    --ab-gap: 4;
    --ab-row-height: 21;
    --ab-path-height: 20;
    flex-direction: column;
    align-items: stretch;
    border-width: 0;
    corner-radius: 0;
}

.ab-toolbar {
    flex-direction: row;
    align-items: center;
    height: 23;
    flex-shrink: 0;
    padding-left: 5;
    padding-right: 5;
    gap: 2;
    background-color: var(--editor-toolbar);
    border-bottom-width: 1;
    border-bottom-color: var(--editor-border);
}

.ab-body {
    flex-direction: row;
    align-items: stretch;
    flex-grow: 1;
    flex-basis: 0;
    min-height: 0;
}

.asset-browser .ab-folders {
    background-color: var(--editor-panel);
    min-width: 64;
    max-width: 60%;
    flex-shrink: 1;
    font-size: 12;
}

.ab-folders.ab-auto {
    width: 25%;
    max-width: 204;
}

.asset-browser .ab-splitter {
    cursor: ew-resize;
    width: 5;
    flex-shrink: 0;
    border-left-width: 1;
    border-left-color: var(--editor-border);
}

.asset-browser .ab-splitter:hover {
    border-left-color: var(--editor-accent);
}

.ab-content {
    flex-direction: column;
    align-items: stretch;
    flex-grow: 1;
    flex-basis: 0;
    min-width: 154;
}

.ab-row {
    flex-direction: row;
    align-items: stretch;
    height: var(--ab-row-height);
    flex-shrink: 0;
}

.ab-breadcrumbs {
    padding-left: 2;
    padding-right: var(--ab-gap);
    font-size: 12;
}

.ab-name-editor, .ab-range {
    gap: var(--ab-gap);
    padding-left: var(--ab-gap);
    padding-right: var(--ab-gap);
    margin-top: 2;
    margin-bottom: 2;
}

.ab-tool, .ab-clear, .ab-separator {
    flex-direction: row;
    align-items: center;
    justify-content: center;
}

.ab-tool {
    width: 25;
    height: 20;
    flex-shrink: 0;
}

.ab-tool.ab-create {
    width: 29;
}

.asset-browser Button.ab-tool, .asset-browser Button.ab-clear, .asset-browser Button.ab-crumb, .asset-browser Button.ab-scope {
    background-color: #00000000;
    border-width: 0;
    corner-radius: 3;
    color: var(--editor-text);
    font-size: 12;
}

.asset-browser Button.ab-tool:hover, .asset-browser Button.ab-clear:hover, .asset-browser Button.ab-crumb:hover, .asset-browser Button.ab-scope:hover, .asset-browser .ab-separator:hover {
    background-color: var(--editor-field-hover);
}

.asset-browser Button.ab-tool:active, .asset-browser Button.ab-tool:selected, .asset-browser Button.ab-scope:selected {
    background-color: var(--editor-selected);
    color: var(--editor-text);
}

.asset-browser Button.ab-tool:disabled, .asset-browser Button.ab-clear:disabled {
    background-color: #00000000;
    border-width: 0;
}

.asset-browser Button.ab-crumb {
    flex-direction: row;
    align-items: stretch;
    padding-left: 2;
    padding-right: 2;
    min-width: 0;
}

.asset-browser Text.ab-crumb-label {
    flex-grow: 1;
    flex-basis: 0;
    min-width: 0;
    font-size: 12;
    color: var(--editor-text);
    text-align: left;
    white-space: nowrap;
    text-overflow: ellipsis;
}

.ab-icon {
    width: 16;
    height: 16;
}

.ab-caret {
    width: 9;
    height: 9;
}

.ab-separator {
    width: 13;
    flex-shrink: 0;
}

.ab-small-icon {
    width: 13;
    height: 13;
    align-self: center;
}

.ab-search-column {
    flex-direction: row;
    align-items: center;
    justify-content: flex-end;
    flex-grow: 1;
    flex-basis: 0;
    min-width: 68;
    margin-right: 3;
}

.asset-browser .ab-search-box {
    flex-direction: row;
    align-items: center;
    flex-grow: 1;
    flex-shrink: 1;
    flex-basis: 0;
    max-width: 320;
    height: 18;
    padding-left: 3;
    background-color: var(--editor-field);
    border-color: var(--editor-border);
    border-width: 1;
    corner-radius: 4;
}

.asset-browser TextField.ab-search-input {
    flex-grow: 1;
    flex-basis: 0;
    min-width: 0;
    height: 16;
    background-color: #00000000;
    border-width: 0;
    color: var(--editor-text);
    font-size: 12;
}

.ab-clear {
    width: 17;
    height: 16;
    flex-shrink: 0;
}

.ab-range-label {
    width: 48;
    flex-shrink: 0;
    font-size: 12;
}

.ab-scope-buttons {
    flex-direction: row;
    align-items: stretch;
    gap: 2;
    flex-shrink: 0;
}

.ab-scope-all {
    width: 35;
}

.ab-scope-packages {
    width: 90;
}

.ab-scope-assets {
    width: 75;
}

.ab-scope-folder {
    width: 113;
}

.ab-scope-dropdown {
    width: 180;
    min-width: 0;
    flex-shrink: 1;
}

.ab-name {
    flex-grow: 3;
    flex-basis: 0;
    min-width: 40;
}

.ab-confirm {
    flex-grow: 1;
    flex-basis: 0;
    min-width: 48;
}

.ab-viewport {
    flex-direction: row;
    align-items: stretch;
    flex-grow: 1;
    flex-basis: 0;
}

.ab-grid, .ab-fill {
    flex-grow: 1;
    flex-basis: 0;
}

.asset-browser Panel.ab-browser-row {
    border-width: 0;
    border-left-width: 0;
    corner-radius: 0;
}

.asset-browser Panel.ab-browser-row:hover {
    background-color: var(--editor-field-hover);
}

.asset-browser Panel.ab-browser-row.editor-row--selected {
    background-color: var(--editor-subasset-selection);
    border-width: 0;
    border-left-width: 0;
}

.asset-browser Panel.ab-browser-row.ab-inactive.editor-row--selected {
    background-color: var(--editor-asset-label-inactive);
}

.asset-browser Panel.ab-browser-row.editor-row--drop-target {
    background-color: var(--editor-accent-muted);
    border-width: 1;
    border-left-width: 1;
    border-color: var(--editor-accent);
}

.asset-browser Text.ab-row-label, .asset-browser Text.ab-path-label {
    color: var(--editor-text);
    font-size: 12;
    white-space: nowrap;
    text-overflow: ellipsis;
}

.asset-browser Panel.ab-browser-row.editor-row--selected Text.ab-row-label {
    color: var(--editor-subasset-selection-text);
}

.asset-browser Panel.ab-browser-row.ab-inactive Text.ab-row-label {
    color: var(--editor-text);
}

.asset-browser Text.ab-row-heading {
    font-style: bold;
}

.asset-browser .ab-grid {
    font-size: 11;
}

.asset-browser .ab-subasset-slate {
    color: var(--editor-subasset-slate);
    box-shadow: 0 3px 2px var(--editor-subasset-shadow);
}

.asset-browser .ab-preview-selected {
    background-color: var(--editor-asset-preview-selected);
}

.asset-browser .ab-grid-label-selected {
    background-color: var(--editor-subasset-selection);
    corner-radius: 4;
}

.asset-browser .ab-grid-label-inactive {
    background-color: var(--editor-asset-label-inactive);
    corner-radius: 4;
}

.asset-browser Text.ab-grid-label-text {
    color: var(--editor-text);
    font-size: 11;
    white-space: nowrap;
    text-overflow: ellipsis;
    text-align: center;
}

.asset-browser Text.ab-grid-label-active {
    color: var(--editor-subasset-selection-text);
}

.asset-browser .ab-subasset-disclosure-background {
    background-color: var(--editor-subasset-disclosure-background);
    corner-radius: 16;
}

.asset-browser .ab-subasset-disclosure-arrow {
    color: var(--editor-subasset-disclosure-arrow);
}

.ab-scrollbar {
    width: 13;
}

.asset-browser .ab-footer {
    flex-direction: column;
    align-items: stretch;
    max-height: 40%;
}

.ab-path-segments {
    flex-direction: column;
    align-items: stretch;
    flex-shrink: 1;
}

.ab-path-row {
    flex-direction: row;
    align-items: center;
    height: var(--ab-path-height);
    padding-left: 2;
    padding-right: 3;
    gap: 3;
}

.ab-path-label {
    flex-grow: 1;
    flex-basis: 0;
    min-width: 0;
    height: var(--ab-path-height);
}

.ab-size {
    width: 55;
    flex-shrink: 0;
    height: var(--ab-path-height);
    margin-right: var(--ab-gap);
}
