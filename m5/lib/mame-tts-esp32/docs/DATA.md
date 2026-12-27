# Training data

This project trains nothing and contains no training data. It uses two model files of [mame-tts](https://github.com/shunmoridev/mame-tts) unchanged, and, in my-stack-chan, the voice of 30 KB of [kome-tts](https://github.com/satoru-net/kome-tts) in place of the voice of mame-tts. Where their training data came from is documented by mame-tts, and copied here without changes: [DATA.upstream.md](DATA.upstream.md) (Japanese; its relative links refer to the mame-tts repository).

In short:

| Model | Learned from |
|---|---|
| mame-yomi (readings, accents) | Texts from Aozora Bunko, MDN Japanese (CC BY-SA 2.5), JGLUE, WikipediaAnnotatedCorpus and UD_Japanese-GSD (CC BY-SA 4.0), labelled with Haqumei; words from naist-jdic, UniDic and wordfreq |
| kome-tts, 30 KB (voice) | According to kome-tts: output of chibi-tts, whose voice mio it imitates |
| english (pronunciation) | CMUdict, and words.tsv of chibi-yomi |

chibi-tts itself learned from synthetic speech of [Irodori-TTS v4.1-Small](https://huggingface.co/Aratako/Irodori-TTS-v4.1-Small) (MIT). According to mame-tts, its model card does not say in detail which recordings it was trained on. If you plan commercial use, take this into account and decide for yourself.
