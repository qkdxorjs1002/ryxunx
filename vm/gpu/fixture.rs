// SPDX-License-Identifier: GPL-2.0-or-later
// Build a synthetic fixture with metal2vulkan's own test-container writer.
// This does not require Apple's SDK or a proprietary precompiled shader.
use metal2vulkan_devtools::metallib::{metallib, wrap, MtlbFunction};
use std::{env, fs, io};

fn main() -> io::Result<()> {
    let args: Vec<_> = env::args_os().collect();
    assert_eq!(args.len(), 3);
    let module = fs::read(&args[1])?;
    let function = MtlbFunction {
        name: "ryx_words",
        type_code: 2,
        bitcode: wrap(&module),
        constants: vec![],
        public: vec![],
        tags: vec![],
    };
    fs::write(&args[2], metallib(&[function]))
}
