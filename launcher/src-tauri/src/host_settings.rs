// SPDX-License-Identifier: GPL-3.0-or-later
//! `Crest-launcher.exe --describe-settings`: prints the settings of Crest.ini and controls.ini a launcher that hosts Crest can offer,
//! as one JSON document (the format is in docs/HOSTING.md). It is host-settings.json, made by launcher/scripts/gen-host-settings.mjs
//! from the Settings page's own schema (src/settings-schema.js) on every `npm run build`, and built into this exe, so the
//! description always matches the release it ships in.

use std::io::Write;

const DESCRIPTION: &str = include_str!("../host-settings.json");

pub fn run() -> i32 {
    let mut out = std::io::stdout().lock();
    let ok = out.write_all(DESCRIPTION.as_bytes()).and_then(|_| out.flush()).is_ok();
    if ok { 0 } else { 1 }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_description_is_json_of_format_1_with_both_files() {
        let v: serde_json::Value = serde_json::from_str(DESCRIPTION).unwrap();
        assert_eq!(v["format"], 1);
        assert_eq!(v["files"]["game"]["name"], crate::settings::GAME_INI);
        assert_eq!(v["files"]["controls"]["name"], crate::settings::CONTROLS_INI);
        let fields: Vec<&serde_json::Value> = v["sections"].as_array().unwrap().iter().flat_map(|s| s["fields"].as_array().unwrap()).collect();
        assert!(fields.len() > 20);
        // every field says how to write it: one key, two keys, or the keys each choice sets
        for f in fields {
            let opts = f["options"].as_array();
            assert!(f["key"].is_string() || f["keys"].is_array() || opts.is_some_and(|o| o.iter().all(|c| c["set"].is_object())), "{f}");
            assert!(f["label"]["en"].is_string(), "{f}");
        }
    }
}
