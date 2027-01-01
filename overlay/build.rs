use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn main() {
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR"));
    let out_dir = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR"));
    let sladar_src = manifest_dir.join("../src");
    let bridge_cpp = manifest_dir.join("cpp/direct_bridge.cpp");

    let sources = [
        sladar_src.join("memory.cpp"),
        sladar_src.join("schema.cpp"),
        sladar_src.join("collector.cpp"),
        bridge_cpp,
    ];

    for path in &sources {
        println!("cargo:rerun-if-changed={}", path.display());
    }
    for header in ["memory.h", "model.h", "schema.h", "source.h"] {
        println!("cargo:rerun-if-changed={}", sladar_src.join(header).display());
    }

    let cxx = env::var("CXX").unwrap_or_else(|_| "c++".to_string());
    let mut objects = Vec::with_capacity(sources.len());

    for src in &sources {
        let stem = src.file_stem().and_then(|s| s.to_str()).expect("valid stem");
        let obj = out_dir.join(format!("{stem}.o"));
        let status = Command::new(&cxx)
            .arg("-std=c++20")
            .arg("-O2")
            .arg("-fPIC")
            .arg("-Wall")
            .arg("-Wextra")
            .arg(format!("-I{}", sladar_src.display()))
            .arg("-c")
            .arg(src)
            .arg("-o")
            .arg(&obj)
            .status()
            .unwrap_or_else(|e| panic!("failed to spawn C++ compiler `{cxx}`: {e}"));
        assert!(
            status.success(),
            "C++ compilation failed for {}",
            src.display()
        );
        objects.push(obj);
    }

    let archive = out_dir.join("libsladar_direct_bridge.a");
    if Path::new(&archive).exists() {
        let _ = std::fs::remove_file(&archive);
    }
    let status = Command::new("ar")
        .arg("rcs")
        .arg(&archive)
        .args(&objects)
        .status()
        .expect("failed to invoke ar");
    assert!(status.success(), "ar failed creating {}", archive.display());

    println!("cargo:rustc-link-search=native={}", out_dir.display());
    println!("cargo:rustc-link-lib=static=sladar_direct_bridge");
    println!("cargo:rustc-link-lib=stdc++");
    println!("cargo:rustc-link-lib=dl");
    println!("cargo:rustc-link-lib=pthread");
}
