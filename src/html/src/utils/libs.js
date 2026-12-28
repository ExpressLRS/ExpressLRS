// =========================================================

import {html} from "lit"

export function _(el) {
    return document.getElementById(el)
}

// unavailable: optional bitmask, bit n greys out option n (except the selected one, so it stays visible)
export function _renderOptions(options, selected, unavailable = 0) {
    return options.map(
        (label, index) => html`
            <option .value="${index.toString()}" ?selected="${index === selected}"
                    ?disabled="${index !== selected && ((unavailable >>> index) & 1) === 1}">${label}</option>
        `
    )
}

export function _uintInput(e) {
    if (e.which !== 8 && e.which !== 0 && e.which < 48 || e.which > 57)
        e.preventDefault()
}

export function _intInput(e) {
    if (e.which !== 8 && e.which !== 0 && e.which !== 45 && e.which < 48 || e.which > 57)
        e.preventDefault()
}

export function _floatInput(e) {
    if (e.which !== 8 && e.which !== 0 && e.which !== 45 && e.which !== 46 && e.which < 48 || e.which > 57)
        e.preventDefault()
}

export function _arrayInput(e) {
    if (e.which !== 32 && e.which !== 44 && e.which !== 45)
        _intInput(e)
}
