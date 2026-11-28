fn main() {
    if let Err(error) = ben_shell::run() {
        eprintln!("ben: {error}");
        std::process::exit(1);
    }
}
