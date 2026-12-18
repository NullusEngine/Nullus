.asset-browser {
    --ab-gap: 4;
    --ab-row-height: 25;
    --ab-path-height: 17;
    flex-direction: row;
    align-items: stretch;
}

.ab-folders {
    min-width: 50;
    max-width: 60%;
    flex-shrink: 1;
}

.ab-folders.ab-auto {
    width: 27%;
    max-width: 225;
}

.ab-splitter {
    width: 6;
}

.ab-content {
    flex-direction: column;
    align-items: stretch;
    flex-grow: 1;
    flex-basis: 0;
    min-width: 154;
    padding-top: var(--ab-gap);
    padding-right: var(--ab-gap);
}

.ab-content.ab-single {
    padding-left: var(--ab-gap);
}

.ab-row {
    flex-direction: row;
    align-items: stretch;
    height: var(--ab-row-height);
    margin-bottom: var(--ab-gap);
}

.ab-toolbar, .ab-name-editor {
    gap: var(--ab-gap);
}

.ab-tool, .ab-clear, .ab-separator {
    flex-direction: row;
    align-items: center;
    justify-content: center;
}

.ab-tool {
    width: 28;
    min-width: 16;
    flex-shrink: 1;
}

.ab-icon, .ab-separator {
    width: 16;
}

.ab-icon {
    height: 16;
}

.ab-small-icon {
    width: 14;
    height: 14;
    align-self: center;
}

.ab-search-column {
    flex-direction: row;
    align-items: stretch;
    justify-content: flex-end;
    flex-grow: 1;
    flex-basis: 0;
    min-width: 64;
}

.ab-search-box {
    flex-direction: row;
    align-items: stretch;
    flex-grow: 1;
    max-width: 420;
    padding-left: var(--ab-gap);
    background-color: var(--editor-field);
    border-color: var(--editor-border);
    border-width: 1;
    corner-radius: 2;
}

TextField.ab-search-input {
    flex-grow: 1;
    flex-basis: 0;
    background-color: #00000000;
    border-width: 0;
    color: var(--editor-text);
    font-size: var(--editor-font-body);
}

.ab-clear {
    width: 18;
}

.ab-range-label {
    width: 62;
}

.ab-scope-buttons {
    flex-direction: row;
    align-items: stretch;
    gap: 8;
}

.ab-scope-all {
    width: 40;
}

.ab-scope-packages {
    width: 102;
}

.ab-scope-assets {
    width: 86;
}

.ab-scope-folder {
    width: 128;
}

.ab-scope-dropdown {
    width: 180;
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

.asset-browser .ab-grid {
    font-size: 11;
}

.asset-browser .ab-subasset-slate {
    color: var(--editor-subasset-slate);
    border-color: var(--editor-subasset-shadow);
    border-width: 0;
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

.ab-footer {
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
    gap: 2;
}

.ab-path-label {
    flex-grow: 1;
    flex-basis: 0;
    height: var(--ab-path-height);
    text-overflow: ellipsis;
    white-space: nowrap;
}

.ab-size {
    width: 55;
    height: var(--ab-path-height);
    margin-right: var(--ab-gap);
}
