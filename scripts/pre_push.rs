use std::{process::Command, time::Instant};

fn run(program: &str, args: &[&str]) -> Result<(), String> {
    println!("\n> {program} {}", args.join(" "));
    let start = Instant::now();
    let status = Command::new(program)
        .args(args)
        .status()
        .map_err(|err| format!("{program}: {err}"))?;
    println!(
        "{program}: {status} ({:.1}s)",
        start.elapsed().as_secs_f32()
    );
    if !status.success() {
        return Err(format!("{program} failed; pre-push checks stopped"));
    }
    Ok(())
}

fn main() -> Result<(), String> {
    let start = Instant::now();
    run("git", &["diff", "--check"])?;
    run("git", &["diff", "--cached", "--check"])?;
    run(
        "cmake",
        &[
            "-S",
            ".",
            "-B",
            "build-local",
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DKICKLOCK_ENABLE_PLUGINVAL=ON",
            "-DPLUGINVAL_STRICTNESS=10",
        ],
    )?;
    run(
        "cmake",
        &[
            "--build",
            "build-local",
            "--config",
            "Release",
            "--parallel",
            "4",
        ],
    )?;
    run(
        "ctest",
        &[
            "--test-dir",
            "build-local",
            "-C",
            "Release",
            "--output-on-failure",
            "--no-tests=error",
        ],
    )?;
    run(
        "pwsh",
        &[
            "-NoProfile",
            "-File",
            "scripts/package-windows-vst3.ps1",
            "-BuildDir",
            "build-local",
            "-OutputZip",
            "build-local/KickLock-Windows-VST3.zip",
        ],
    )?;
    println!(
        "Windows pre-push passed in {:.1}s",
        start.elapsed().as_secs_f32()
    );
    Ok(())
}
