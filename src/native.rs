use super::*;
fn channel_hex(c: &str) -> Result<String> {
    Ok(format!("0x{:06X}u", rgb(c)?))
}
pub fn header(t: &Theme) -> Result<String> {
    t.validate()?;
    Ok(format!("namespace luma_config {{\nconstexpr unsigned surface={}, accent={}, inactive={};\nconstexpr unsigned alpha={}, radius={}, border={};\n}}\n",
 channel_hex(&t.surface)?,channel_hex(&t.accent)?,channel_hex(&t.inactive)?,
 (u32::from(t.opacity)*255+50)/100,t.radius,t.border))
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn compile_theme() {
        let mut t: Theme = serde_json::from_str(include_str!("../themes/ember.json")).unwrap();
        let s = header(&t).unwrap();
        assert!(s.contains("0xF2BDB8u") && s.contains("alpha=227"));
        t.accent = "invalid".into();
        assert!(header(&t).is_err());
    }
}
