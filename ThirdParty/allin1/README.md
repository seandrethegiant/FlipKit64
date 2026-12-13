# All-In-One music structure model

`allinone16.bin` holds the eight `harmonix-fold*` checkpoints of **All-In-One** by Taejun Kim and Juhan Nam
("All-In-One Metrical and Functional Structure Analysis with Neighborhood Attentions on Demixed Audio",
WASPAA 2023; https://github.com/mir-aidj/all-in-one, weights at https://huggingface.co/taejunkim/allinone),
MIT licensed (see `LICENSE`). They are stored as 16-bit floats in the order `Source/SongSections.cpp` reads,
made by `tools/export_allin1_weights.py`.

`Source/SongSections.cpp` is a C++ port of the model's inference: madmom's log-filtered spectrogram, the
network, and All-In-One's section post-processing. Its neighbourhood attention follows the pure-PyTorch
re-implementation of NATTEN in `all-in-one-infer` by Bo-Yu Chen (MIT, see `LICENSE-all-in-one-infer`).
The port was checked against PyTorch: the same outputs to within 5e-6 with 32-bit weights, and the same
sections with these 16-bit ones.
