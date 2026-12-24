# ESP Web Tools 10.4.0, one change
`install-dialog-im156JnI.js`: a manifest with `"keep_data": true` starts the install without erasing and without the "Erase
device" question (two places, `this._manifest.keep_data?this._startInstall(!1):...`). Upstream can only ask or always erase.
Make the same change after updating these files.
