import {html, LitElement} from 'lit';
import {customElement, property} from "lit/decorators.js";

@customElement('file-drop')
export class FileDrop extends LitElement {
    @property()
    accessor label

    constructor() {
        super();
        this._actions = null;
        this._content = null;
    }

    createRenderRoot() {
        return this;
    }

    connectedCallback() {
        // Capture the initial light-DOM children before Lit renders.
        // This emulates <slot> when using light DOM (createRenderRoot returns `this`):
        // children with slot="actions" go next to the upload button, the rest into the drop zone.
        if (this._content === null) {
            const isAction = (node) => node instanceof Element && node.slot === 'actions';
            const nodes = [...this.childNodes];
            this._actions = nodes.filter(isAction);
            this._content = nodes.filter((node) => !isAction(node));
            this.replaceChildren();
        }
        super.connectedCallback();
    }

    render() {
        return html`
            <button class="mui-btn mui-btn--small mui-btn--primary upload">
                <label>
                    ${this.label}
                    <input type="file" id="fileselect" name="fileselect[]" @change=${this._selectFiles} />
                </label>
            </button>
            ${this._actions}
            <div
                    class="drop-zone"
                    @dragover=${this._handleDragOver}
                    @dragleave=${this._handleDragLeave}
                    @drop=${this._handleDrop}
            >
                ${this._content}
            </div>
        `;
    }

    _handleDragOver(event) {
        event.preventDefault(); // This is necessary to allow a drop.
        event.target.classList.add('dragover');
    }

    _handleDragLeave(event) {
        event.target.classList.remove('dragover');
    }

    _handleDrop(event) {
        event.preventDefault(); // Prevent file from being opened by the browser.
        event.target.classList.remove('dragover');
        this._callback(event.dataTransfer.files);
    }

    _selectFiles(event) {
        this._callback(event.target.files);
    }

    _callback(files) {
        if (files.length) {
            // Dispatch a custom 'file-drop' event with the files in the detail property.
            this.dispatchEvent(new CustomEvent('file-drop', {
                detail: {files},
                bubbles: true,
                composed: true
            }));
        }

    }
}
