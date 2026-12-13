//! A disc image as nod reads it: one file, or the parts an image larger than 4 GB is kept in on a FAT32 drive
//! (`game.wbfs`, `game.wbf1`...; `game.iso`, `game.iso.1`...; `game.part0.iso`, `game.part1.iso`...).

use anyhow::{bail, Context, Result};
use std::fs::File;
use std::io::{self, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::Arc;

#[derive(Debug)]
struct Part {
    name: String,
    file: File,
    begin: u64,
    size: u64,
}

/// An image's parts as one stream, read with positional reads, so nod's clones of it never share a file position.
#[derive(Clone, Debug)]
pub struct DiscSource {
    parts: Arc<Vec<Part>>,
    length: u64,
    position: u64,
}

impl DiscSource {
    /// The image `path` names, with the parts that lie beside it; a later part given is the image's too.
    pub fn open(path: &Path) -> Result<Self> {
        let mut files = Vec::new();
        for part in parts_beside(path) {
            let file = File::open(&part).with_context(|| format!("{} cannot be opened", part.display()))?;
            files.push((part.display().to_string(), file));
        }
        Self::of_files(files)
    }

    /// An image's open files, each with its name, in any order: their names say it (a file picker gives several in its own).
    pub fn of_files(mut files: Vec<(String, File)>) -> Result<Self> {
        if files.is_empty() {
            bail!("no file was given");
        }
        files.sort_by_cached_key(|(name, _)| part_number(name));
        let mut parts = Vec::with_capacity(files.len());
        let mut length = 0u64;
        for (name, mut file) in files {
            // A document of an online folder can come as a pipe, which gives its bytes once and in order.
            let size = match file.seek(SeekFrom::End(0)) {
                Ok(size) => size,
                Err(_) => bail!("{name} cannot be read from its middle, as a disc image is. Download the file to this device first"),
            };
            parts.push(Part { name, file, begin: length, size });
            length = length.checked_add(size).context("the disc image is too large")?;
        }
        Ok(DiscSource { parts: Arc::new(parts), length, position: 0 })
    }

    /// The same image from its start.
    pub fn again(&self) -> Self {
        DiscSource { position: 0, ..self.clone() }
    }

    /// Its first file's name.
    pub fn name(&self) -> &str {
        &self.parts[0].name
    }

    /// Refuses a WBFS image that is not all here, naming the part that is missing: its header says how large the whole is.
    pub(crate) fn whole(&self) -> Result<()> {
        let mut header = [0u8; 12];
        if self.again().read_exact(&mut header).is_err() || &header[..4] != b"WBFS" || header[8] >= 32 {
            return Ok(()); // the reader says what it is
        }
        self.holds(u64::from(u32::from_be_bytes([header[4], header[5], header[6], header[7]])) << header[8])
    }

    /// Refuses an image whose first `whole` bytes are not all here, naming the part that is missing.
    pub(crate) fn holds(&self, whole: u64) -> Result<()> {
        if self.length >= whole {
            return Ok(());
        }
        let last = &self.parts[self.parts.len() - 1].name;
        let next = next_part(last).unwrap_or_else(|| "its next part".to_owned());
        bail!(
            "{} ends too soon: {} of its {whole} bytes are here. If the disc image is kept in parts, put {next} beside it or choose all its \
             parts. If it is not, dump the disc again",
            self.name(),
            self.length
        )
    }

    fn read_at(&self, buffer: &mut [u8], offset: u64) -> io::Result<usize> {
        let at = self.parts.partition_point(|part| part.begin + part.size <= offset);
        let Some(part) = self.parts.get(at) else { return Ok(0) };
        let inside = offset - part.begin;
        let room = usize::try_from(part.size - inside).unwrap_or(usize::MAX).min(buffer.len());
        let buffer = &mut buffer[..room];
        #[cfg(unix)]
        {
            use std::os::unix::fs::FileExt;
            part.file.read_at(buffer, inside)
        }
        #[cfg(windows)]
        {
            use std::os::windows::fs::FileExt;
            part.file.seek_read(buffer, inside)
        }
    }
}

impl Read for DiscSource {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        let read = self.read_at(buffer, self.position)?;
        self.position += read as u64;
        Ok(read)
    }
}

impl Seek for DiscSource {
    fn seek(&mut self, from: SeekFrom) -> io::Result<u64> {
        let target = match from {
            SeekFrom::Start(offset) => Some(offset),
            SeekFrom::End(delta) => self.length.checked_add_signed(delta),
            SeekFrom::Current(delta) => self.position.checked_add_signed(delta),
        };
        self.position = target.ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "seek before the start"))?;
        Ok(self.position)
    }
}

/// How a part's name counts: what stands before its number, and what follows it.
enum Numbered {
    /// `.wbfs`, then `.wbf1`: the last letter's place takes the number.
    Wbfs { stem: String, number: u32 },
    /// `.part0.iso`, and `.iso.1` with an empty `tail`.
    Digits { head: String, digits: usize, number: u32, tail: String },
}

fn numbered(name: &str) -> Option<Numbered> {
    let lower = name.to_ascii_lowercase(); // the same length, byte for byte
    let last = name.char_indices().next_back()?.0;
    if lower.ends_with(".wbfs") {
        return Some(Numbered::Wbfs { stem: name[..last].to_owned(), number: 0 });
    }
    if lower[..last].ends_with(".wbf") && name.as_bytes()[last].is_ascii_digit() {
        return Some(Numbered::Wbfs { stem: name[..last].to_owned(), number: name[last..].parse().ok()? });
    }
    let digits_at_end = |text: &str| text.bytes().rev().take_while(u8::is_ascii_digit).count();
    let digits_at_start = |text: &str| text.bytes().take_while(u8::is_ascii_digit).count();
    let part_word = lower.rfind(".part").map(|at| at + ".part".len()).filter(|&at| digits_at_start(&name[at..]) > 0);
    let before = &lower[..name.len() - digits_at_end(name)];
    let (head, tail) = match part_word {
        Some(at) => name.split_at(at + digits_at_start(&name[at..])),
        None if before.len() < name.len() && (before.ends_with(".iso.") || before.ends_with(".gcm.")) => (name, ""),
        None => return None,
    };
    let digits = digits_at_end(head);
    let number = head[head.len() - digits..].parse().ok()?;
    Some(Numbered::Digits { head: head[..head.len() - digits].to_owned(), digits, number, tail: tail.to_owned() })
}

impl Numbered {
    fn number(&self) -> u32 {
        match self {
            Numbered::Wbfs { number, .. } | Numbered::Digits { number, .. } => *number,
        }
    }

    /// The same image's part `number`.
    fn name(&self, number: u32) -> Option<String> {
        match self {
            Numbered::Wbfs { stem, .. } if number == 0 => {
                let upper = stem.ends_with(|c: char| c.is_ascii_uppercase());
                Some(format!("{stem}{}", if upper { 'S' } else { 's' }))
            }
            Numbered::Wbfs { stem, .. } => (number <= 9).then(|| format!("{stem}{number}")),
            Numbered::Digits { head, digits, tail, .. } => Some(format!("{head}{number:0digits$}{tail}", digits = *digits)),
        }
    }
}

/// Where a part's name stands among its image's: a whole image's name first.
fn part_number(name: &str) -> u32 {
    numbered(name).map_or(0, |n| n.number())
}

/// The name of the part after `name`.
fn next_part(name: &str) -> Option<String> {
    match numbered(name) {
        Some(n) => n.name(n.number().checked_add(1)?),
        None => Some(format!("{name}.1")),
    }
}

/// `path`'s image, part by part: the files beside it whose names go on from its first part's.
fn parts_beside(path: &Path) -> Vec<PathBuf> {
    // A name that is no text counts no part: it is read alone.
    let Some(name) = path.file_name().and_then(|name| name.to_str()) else { return vec![path.to_path_buf()] };
    let is_beside = |name: &String| path.with_file_name(name).is_file();
    let mut names = Vec::new();
    let mut next = match numbered(name) {
        Some(n) => {
            // From the part given back to the image's first.
            let mut first = n.number();
            while let Some(_before) = first.checked_sub(1).and_then(|number| n.name(number)).filter(is_beside) {
                first -= 1;
            }
            // `game.iso.1` and `game.part1.iso` follow `game.iso`.
            if let Numbered::Digits { head, tail, .. } = &n {
                let whole = match tail.is_empty() {
                    true => head.trim_end_matches('.').to_owned(),
                    false => format!("{}{tail}", &head[..head.len() - ".part".len()]),
                };
                names.extend(Some(whole).filter(|whole| first == 1 && is_beside(whole)));
            }
            names.push(if first == n.number() { name.to_owned() } else { n.name(first).unwrap_or_else(|| name.to_owned()) });
            next_part(&names[names.len() - 1])
        }
        None => {
            names.push(name.to_owned());
            let image = Path::new(name);
            let stem = image.file_stem().and_then(|s| s.to_str()).unwrap_or(name);
            let extension = image.extension().and_then(|s| s.to_str()).unwrap_or("");
            [format!("{name}.1"), format!("{name}.001"), format!("{stem}.part1.{extension}")]
                .into_iter()
                .find(|part| numbered(part).is_some() && is_beside(part))
        }
    };
    while let Some(part) = next.filter(is_beside) {
        next = next_part(&part);
        names.push(part);
    }
    names.into_iter().map(|name| path.with_file_name(name)).collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    fn names(paths: Vec<PathBuf>) -> Vec<String> {
        paths.iter().map(|p| p.file_name().unwrap().to_str().unwrap().to_owned()).collect()
    }

    #[test]
    fn an_images_parts_are_found_by_name_from_any_of_them() {
        let cases: [&[&str]; 9] = [
            &["game.wbfs", "game.wbf1", "game.wbf2"],
            &["GAME.WBFS", "GAME.WBF1"],
            &["a.iso", "a.iso.1", "a.iso.2"],
            &["b.iso.0", "b.iso.1"],
            &["c.iso.001", "c.iso.002", "c.iso.003"],
            &["d.part0.iso", "d.part1.iso"],
            &["e.part1.iso", "e.part2.iso"],
            &["f.iso", "f.part1.iso", "f.part2.iso"],
            &["Süper (1).wbfs", "Süper (1).wbf1"],
        ];
        for parts in cases {
            let folder = tempfile::tempdir().unwrap();
            for part in parts {
                fs::write(folder.path().join(part), part).unwrap();
            }
            fs::write(folder.path().join("other.iso.1"), "another image's").unwrap();
            for given in parts {
                assert_eq!(names(parts_beside(&folder.path().join(given))), parts.to_vec(), "given {given}");
            }
            let mut shuffled: Vec<(String, File)> =
                parts.iter().rev().map(|p| (p.to_string(), File::open(folder.path().join(p)).unwrap())).collect();
            shuffled.rotate_left(1);
            let mut text = String::new();
            DiscSource::of_files(shuffled).unwrap().read_to_string(&mut text).unwrap();
            assert_eq!(text, parts.concat(), "a picker's order is not the parts'");
        }
        // Names that only look numbered are whole images.
        let folder = tempfile::tempdir().unwrap();
        for name in ["Mario 64.iso", "Mario 65.iso", "disc.1", "disc.2", "x.rvz", "7"] {
            fs::write(folder.path().join(name), name).unwrap();
        }
        for name in ["Mario 64.iso", "disc.1", "x.rvz", "7"] {
            assert_eq!(names(parts_beside(&folder.path().join(name))), [name]);
        }
    }

    #[test]
    fn parts_read_as_one_stream_over_their_seams() {
        let folder = tempfile::tempdir().unwrap();
        let whole: Vec<u8> = (0..1000u32).map(|i| (i * 7) as u8).collect();
        for (name, range) in [("a.wbfs", 0..333), ("a.wbf1", 333..333), ("a.wbf2", 333..700), ("a.wbf3", 700..1000)] {
            fs::write(folder.path().join(name), &whole[range]).unwrap();
        }
        let mut source = DiscSource::open(&folder.path().join("a.wbfs")).unwrap();
        for (start, length) in [(0usize, 1000usize), (332, 2), (333, 1), (699, 2), (999, 1), (300, 500)] {
            source.seek(SeekFrom::Start(start as u64)).unwrap();
            let mut bytes = vec![0u8; length];
            source.read_exact(&mut bytes).unwrap();
            assert_eq!(bytes, whole[start..start + length], "{start}+{length}");
        }
        assert_eq!(source.seek(SeekFrom::End(-1)).unwrap(), 999);
        assert_eq!(source.read(&mut [0u8; 4]).unwrap(), 1);
        assert_eq!(source.read(&mut [0u8; 4]).unwrap(), 0);
        assert!(source.seek(SeekFrom::Current(-2000)).is_err());
        // A clone keeps its own place.
        let mut other = source.clone();
        other.seek(SeekFrom::Start(5)).unwrap();
        assert_eq!(source.stream_position().unwrap(), 1000);
    }

    #[test]
    fn a_missing_part_is_named() {
        let folder = tempfile::tempdir().unwrap();
        // WBFS: 2,048 sectors of 512 bytes, and only half of them here.
        let mut first = vec![0u8; 512 * 1024];
        first[..4].copy_from_slice(b"WBFS");
        first[4..8].copy_from_slice(&2048u32.to_be_bytes());
        first[8] = 9;
        fs::write(folder.path().join("smg.wbfs"), &first).unwrap();
        let error = DiscSource::open(&folder.path().join("smg.wbfs")).unwrap().whole().unwrap_err().to_string();
        assert!(error.contains("smg.wbf1") && error.contains("524288 of its 1048576 bytes"), "{error}");
        fs::write(folder.path().join("smg.wbf1"), vec![0u8; 512 * 1024]).unwrap();
        assert!(DiscSource::open(&folder.path().join("smg.wbfs")).unwrap().whole().is_ok());
    }

    #[cfg(unix)]
    #[test]
    fn a_pipe_is_refused_with_what_to_do() {
        use std::os::fd::OwnedFd;
        let (reader, _writer) = std::os::unix::net::UnixStream::pair().unwrap();
        let error = DiscSource::of_files(vec![("cloud.iso".into(), File::from(OwnedFd::from(reader)))]).unwrap_err().to_string();
        assert!(error.contains("Download the file to this device first"), "{error}");
    }
}
