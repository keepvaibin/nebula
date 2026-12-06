//! The ray tracing tables checked against the whole game: data/rt_census.tsv names every model and material pair a cook
//! of the game classes (from the cook's NEBULA_RT_CENSUS rows), each with its family; the tests here refuse a shipped
//! table that leaves a family's pair as the families say it must not be (a fire rock as a metal, a crystal cage's
//! painted highlight drawn while tracing, a waterfall as deep water, a tinted crystal, a glow with no light).
//!
//! The census holds names only (the game's own model and material names, as rt_materials.tsv does); the cook's numbers
//! for each pair stay in the report the census was made from (rt-work/assets/full-material-audit.tsv).

#[cfg(test)]
mod dump {
    use super::super::{effects, particle_json, particles, store};

    /// The game's particles written one JSON line each to NEBULA_RT_PARTICLE_CENSUS, from the cooked pak NEBULA_RT_PAK
    /// (`cargo test -- --ignored particle_census`): the census of rt_effects.tsv's rows is made from it.
    #[test]
    #[ignore]
    fn particle_census() {
        let (Some(pak), Some(out)) = (std::env::var_os("NEBULA_RT_PAK"), std::env::var_os("NEBULA_RT_PARTICLE_CENSUS")) else {
            panic!("NEBULA_RT_PAK and NEBULA_RT_PARTICLE_CENSUS name the cooked pak and the census file");
        };
        let pak = std::path::PathBuf::from(pak);
        let ir = particles::read_nptc(&store::read_file(&pak, effects::PARTICLES).unwrap()).unwrap();
        let names = particle_json::names_index(&store::read_file(&pak, effects::PARTICLE_NAMES).unwrap()).unwrap();
        let all = effects::extract(&ir, &names, &|_| true);
        let mut text = String::new();
        for (name, particle) in all["replace"].as_object().unwrap() {
            text.push_str(&serde_json::json!({ "name": name, "particle": particle }).to_string());
            text.push('\n');
        }
        std::fs::write(out, text).unwrap();
    }

    /// The game's stages (a galaxy the game loads has its StageData/<name>/<name>Scenario.arc) and their zones, one a
    /// line, written to NEBULA_RT_STAGE_CENSUS from the cooked pak NEBULA_RT_PAK
    /// (`cargo test -- --ignored stage_census`): rt_stages.tsv's coverage is checked against it.
    #[test]
    #[ignore]
    fn stage_census() {
        let (Some(pak), Some(out)) = (std::env::var_os("NEBULA_RT_PAK"), std::env::var_os("NEBULA_RT_STAGE_CENSUS")) else {
            panic!("NEBULA_RT_PAK and NEBULA_RT_STAGE_CENSUS name the cooked pak and the census file");
        };
        // Each stage folder and what it holds at its top (the pak holds a stage's archives as folders), and the words
        // its tables hold (object and zone names are their ASCII cells).
        type Set = std::collections::BTreeSet<String>;
        let mut tops: std::collections::BTreeMap<String, Set> = Default::default();
        let mut words: std::collections::BTreeMap<String, Set> = Default::default();
        store::visit_folder(&std::path::PathBuf::from(pak), "StageData", &mut |relative, bytes| {
            let mut parts = relative.split('/');
            let (Some(folder), Some(next)) = (parts.next(), parts.next()) else { return };
            tops.entry(folder.to_string()).or_default().insert(next.to_ascii_lowercase());
            let base = folder.strip_suffix("Map").or(folder.strip_suffix("Scenario")).unwrap_or(folder).to_string();
            let found = words.entry(base).or_default();
            for word in bytes.split(|b| !b.is_ascii_alphanumeric()).filter(|w| w.len() >= 3) {
                found.insert(String::from_utf8_lossy(word).into_owned());
            }
        })
        .unwrap();
        // A stage the game loads has its scenario table (<name>Scenario/scenariodata.bcsv); the stage is <name>, the
        // name the renderer finds its row by. Every other folder is a zone placed in a stage. Each line: the stage, then
        // the sky objects (a name ending in Sky, or a Vr dome) its own tables and its zones' tables place.
        let sky = |w: &String| w.ends_with("Sky") || (w.starts_with("Vr") || w.starts_with("VR")) && w.len() > 3;
        let text: String = tops
            .iter()
            .filter_map(|(name, top)| {
                let stage = name.strip_suffix("Scenario")?;
                if !top.contains("scenariodata.bcsv") {
                    return None;
                }
                let own = words.get(stage).cloned().unwrap_or_default();
                let mut skies: Set = own.iter().filter(|w| sky(w)).cloned().collect();
                for zone in own.iter().filter(|w| *w != stage && words.contains_key(*w)) {
                    skies.extend(words[zone].iter().filter(|w| sky(w)).cloned());
                }
                Some(format!("{stage}\t{}\n", skies.into_iter().collect::<Vec<_>>().join(" ")))
            })
            .collect();
        std::fs::write(out, text).unwrap();
    }
}
