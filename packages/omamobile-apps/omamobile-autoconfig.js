// SPDX-License-Identifier: MIT
// Enable Firefox AutoConfig so /usr/lib/firefox/omamobile.cfg can apply
// phone-width chrome CSS and non-locking mobile defaults.
pref("general.config.filename", "omamobile.cfg");
pref("general.config.obscure_value", 0);
// Required so omamobile.cfg can register the chrome user stylesheet via
// nsIStyleSheetService; prefs inside omamobile.cfg use defaultPref() only.
pref("general.config.sandbox_enabled", false);
