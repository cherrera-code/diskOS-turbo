//! LZO1X decompression (the stream liblzo writes and squashfs uses), bounds-checked.

#[derive(Debug, PartialEq, Eq)]
pub struct LzoError;

impl std::fmt::Display for LzoError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("corrupt LZO data")
    }
}

impl std::error::Error for LzoError {}

struct Input<'a> {
    buf: &'a [u8],
    pos: usize,
}

impl Input<'_> {
    fn byte(&mut self) -> Result<usize, LzoError> {
        let b = *self.buf.get(self.pos).ok_or(LzoError)?;
        self.pos += 1;
        Ok(b as usize)
    }

    fn le16(&mut self) -> Result<usize, LzoError> {
        Ok(self.byte()? | (self.byte()? << 8))
    }

    fn run_length(&mut self, base: usize) -> Result<usize, LzoError> {
        let mut t = 0usize;
        while self.buf.get(self.pos) == Some(&0) {
            t += 255;
            self.pos += 1;
            if t > 1 << 24 {
                return Err(LzoError);
            }
        }
        Ok(t + base + self.byte()?)
    }

    fn literals(&mut self, out: &mut Vec<u8>, n: usize, limit: usize) -> Result<(), LzoError> {
        let src = self.buf.get(self.pos..self.pos + n).ok_or(LzoError)?;
        if out.len() + n > limit {
            return Err(LzoError);
        }
        out.extend_from_slice(src);
        self.pos += n;
        Ok(())
    }
}

fn copy_match(out: &mut Vec<u8>, distance: usize, len: usize, limit: usize) -> Result<(), LzoError> {
    if distance == 0 || distance > out.len() || out.len() + len > limit {
        return Err(LzoError);
    }
    let start = out.len() - distance;
    for i in 0..len {
        out.push(out[start + i]);
    }
    Ok(())
}

/// Decompresses one LZO1X block whose output is at most `limit` bytes.
pub fn decompress(src: &[u8], limit: usize) -> Result<Vec<u8>, LzoError> {
    let mut out = Vec::with_capacity(limit);
    let mut ip = Input { buf: src, pos: 0 };
    let mut state;
    let mut first = ip.byte()?;
    if first > 17 {
        let t = first - 17;
        ip.literals(&mut out, t, limit)?;
        state = if t < 4 { t } else { 4 };
        first = ip.byte()?;
    } else {
        state = 0;
    }
    let mut t = first;
    loop {
        let (distance, len, next);
        if t < 16 {
            if state == 0 {
                let n = if t == 0 { ip.run_length(15)? } else { t };
                ip.literals(&mut out, n + 3, limit)?;
                state = 4;
                t = ip.byte()?;
                continue;
            }
            next = t & 3;
            if state != 4 {
                distance = 1 + (t >> 2) + (ip.byte()? << 2);
                len = 2;
            } else {
                distance = 1 + 0x800 + (t >> 2) + (ip.byte()? << 2);
                len = 3;
            }
        } else if t >= 64 {
            next = t & 3;
            distance = 1 + ((t >> 2) & 7) + (ip.byte()? << 3);
            len = (t >> 5) + 1;
        } else if t >= 32 {
            let l = t & 31;
            len = if l == 0 { ip.run_length(31)? } else { l } + 2;
            let v = ip.le16()?;
            distance = 1 + (v >> 2);
            next = v & 3;
        } else {
            let l = t & 7;
            len = if l == 0 { ip.run_length(7)? } else { l } + 2;
            let v = ip.le16()?;
            let d = ((t & 8) << 11) + (v >> 2);
            if d == 0 {
                return if len == 3 && ip.pos == src.len() { Ok(out) } else { Err(LzoError) };
            }
            distance = d + 0x4000;
            next = v & 3;
        }
        copy_match(&mut out, distance, len, limit)?;
        ip.literals(&mut out, next, limit)?;
        state = next;
        t = ip.byte()?;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn literal_only_stream() {
        let data = [17 + 5, b'h', b'e', b'l', b'l', b'o', 0x11, 0, 0];
        assert_eq!(decompress(&data, 64).unwrap(), b"hello");
    }

    #[test]
    fn rejects_truncated() {
        assert_eq!(decompress(&[17 + 5, b'h', b'e'], 64), Err(LzoError));
    }

    #[test]
    fn rejects_overlong_output() {
        let data = [17 + 5, b'h', b'e', b'l', b'l', b'o', 0x11, 0, 0];
        assert_eq!(decompress(&data, 4), Err(LzoError));
    }
}
