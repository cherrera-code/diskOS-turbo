//! The flash plan (`writer/plan.h`): what to do, the image hash and the stock V2.57 base it requires.

use sha2::{Digest, Sha256};

use super::proto::*;

pub struct Base {
    pub len: u32,
    pub sha256: &'static str,
}

/// FiiO V2.57: main kernel (mtd1), recovery kernel (mtd3), recovery rootfs (mtd4, recovery 18).
pub const BASE_V257: [Base; 3] = [
    Base { len: 4_423_744, sha256: "1a9484efcb64c391b23910306e867cb628af07e059d0d1ccc13e85269e030ed2" },
    Base { len: 4_051_008, sha256: "9561ccb7ad1bd752eb421509847760a5a88d4ccb49c8a75eb6710b1e9aaf9113" },
    Base { len: 16_527_360, sha256: "73b0f8e834d36c0fae9b23f8832df59195bd0f4252a42a1afe4dd15ce0898780" },
];

pub struct Plan {
    pub command: u32,
    pub nblocks: u32,
    pub flags: u32,
    pub blocks_per_step: u32,
    pub mib_per_step: u32,
    pub image_sha: [u8; 32],
}

fn unhex(s: &str) -> [u8; 32] {
    let mut out = [0u8; 32];
    for (i, b) in out.iter_mut().enumerate() {
        *b = u8::from_str_radix(&s[i * 2..i * 2 + 2], 16).unwrap();
    }
    out
}

impl Plan {
    pub fn bytes(&self) -> Vec<u8> {
        let mut b = Vec::with_capacity(PLAN_SIZE as usize);
        for w in [PLAN_MAGIC, PROTO_VERSION, PLAN_SIZE, self.command, self.nblocks, self.flags, self.blocks_per_step, self.mib_per_step] {
            b.extend_from_slice(&w.to_le_bytes());
        }
        b.extend_from_slice(&self.image_sha);
        for base in &BASE_V257 {
            b.extend_from_slice(&base.len.to_le_bytes());
            b.extend_from_slice(&unhex(base.sha256));
        }
        b.resize(PLAN_SIZE as usize - 32, 0);
        let self_sha = Sha256::digest(&b);
        b.extend_from_slice(&self_sha);
        b
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn layout() {
        let p = Plan { command: CMD_WRITE, nblocks: 174, flags: FLAG_SKIP_SAME, blocks_per_step: 4, mib_per_step: 2, image_sha: [7; 32] };
        let b = p.bytes();
        assert_eq!(b.len(), 256);
        assert_eq!(&b[0..4], b"DFWP");
        assert_eq!(u32::from_le_bytes(b[16..20].try_into().unwrap()), 174);
        assert_eq!(&b[32..64], &[7u8; 32]);
        assert_eq!(u32::from_le_bytes(b[64..68].try_into().unwrap()), 4_423_744);
        assert_eq!(b[68], 0x1a);
        assert_eq!(u32::from_le_bytes(b[136..140].try_into().unwrap()), 16_527_360);
        assert!(b[172..224].iter().all(|&x| x == 0));
        assert_eq!(&b[224..], Sha256::digest(&b[..224]).as_slice());
    }
}
