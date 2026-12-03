// SPDX-License-Identifier: GPL-3.0-or-later
//! Records the compiler's version, which the About dialog shows beside the crate's.

fn main() {
    let rustc = std::env::var("RUSTC").unwrap_or_else(|_| "rustc".into());
    let version = std::process::Command::new(rustc)
        .arg("--version")
        .output()
        .ok()
        .and_then(|out| String::from_utf8(out.stdout).ok())
        .map(|text| text.split_whitespace().take(2).collect::<Vec<_>>().join(" "))
        .unwrap_or_else(|| "rustc".into());
    println!("cargo:rustc-env=VT_RUSTC_VERSION={version}");
    println!("cargo:rerun-if-changed=build.rs");
}
