use std::fs;
use std::path::Path;

use fastembed::{
    InitOptionsUserDefined, Pooling, QuantizationMode, TextEmbedding, TokenizerFiles,
    UserDefinedEmbeddingModel,
};

pub const MODEL_ID: &str = "all-MiniLM-L6-v2-quantized";
pub const DIMENSIONS: usize = 384;

pub type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

pub struct Embedder {
    model: TextEmbedding,
}

impl Embedder {
    /// Loads the ONNX Runtime from `runtime_library` and the model files from `model_dir`. Nothing is downloaded.
    pub fn load(runtime_library: &Path, model_dir: &Path) -> Result<Self> {
        let environment = ort::init_from(runtime_library)?.build()?;

        let mut model = UserDefinedEmbeddingModel::new(
            fs::read(model_dir.join("model_quantized.onnx"))?,
            TokenizerFiles {
                tokenizer_file: fs::read(model_dir.join("tokenizer.json"))?,
                config_file: fs::read(model_dir.join("config.json"))?,
                special_tokens_map_file: fs::read(model_dir.join("special_tokens_map.json"))?,
                tokenizer_config_file: fs::read(model_dir.join("tokenizer_config.json"))?,
            },
        );
        model.pooling = Some(Pooling::Mean);
        model.quantization = QuantizationMode::Dynamic;

        let options = InitOptionsUserDefined::new().with_environment(environment);
        Ok(Self {
            model: TextEmbedding::try_new_from_user_defined(model, options)?,
        })
    }

    pub fn embed(&mut self, text: &str) -> Result<Vec<f32>> {
        let mut vectors = self.model.embed([text], None)?;
        Ok(vectors.remove(0))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn load_embedder() -> Embedder {
        let library = std::env::var_os("BEN_ORT_LIBRARY")
            .expect("BEN_ORT_LIBRARY should point to the ONNX Runtime library");
        let model_dir = std::env::var_os("BEN_EMBEDDING_MODEL_DIR")
            .expect("BEN_EMBEDDING_MODEL_DIR should point to the model folder");
        Embedder::load(&PathBuf::from(library), &PathBuf::from(model_dir))
            .expect("embedder should load")
    }

    fn cosine_similarity(a: &[f32], b: &[f32]) -> f32 {
        let dot: f32 = a.iter().zip(b).map(|(x, y)| x * y).sum();
        let norm_a: f32 = a.iter().map(|x| x * x).sum::<f32>().sqrt();
        let norm_b: f32 = b.iter().map(|x| x * x).sum::<f32>().sqrt();
        dot / (norm_a * norm_b)
    }

    #[test]
    #[ignore = "needs BEN_ORT_LIBRARY and BEN_EMBEDDING_MODEL_DIR"]
    fn embeds_text_with_expected_dimensions() {
        let mut embedder = load_embedder();
        let vector = embedder
            .embed("list files sorted by date")
            .expect("text should embed");
        assert_eq!(vector.len(), DIMENSIONS);
    }

    #[test]
    #[ignore = "needs BEN_ORT_LIBRARY and BEN_EMBEDDING_MODEL_DIR"]
    fn related_text_is_closer_than_unrelated_text() {
        let mut embedder = load_embedder();
        let sort = embedder
            .embed("sort files by modification time")
            .expect("text should embed");
        let order = embedder
            .embed("order files by date")
            .expect("text should embed");
        let unrelated = embedder
            .embed("play music in the background")
            .expect("text should embed");
        assert!(cosine_similarity(&sort, &order) > cosine_similarity(&sort, &unrelated));
    }
}
