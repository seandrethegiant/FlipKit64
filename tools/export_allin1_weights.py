# Converts the All-In-One checkpoints (https://huggingface.co/taejunkim/allinone, MIT) into ThirdParty/allin1/allinone16.bin.
# Download harmonix-fold0..7 *.pth into /tmp/w first. Loads them with torch.load(weights_only=True).
# Writes the 8 folds as one flat little-endian float16 file (header FKAIO2), tensors in the order SongSections.cpp reads.
import glob, struct, numpy as np, torch
order = []
def emb(): return ['embeddings.conv0.weight','embeddings.conv0.bias','embeddings.conv1.weight','embeddings.conv1.bias',
                   'embeddings.conv2.weight','embeddings.conv2.bias','embeddings.norm.weight','embeddings.norm.bias']
def att(p): return [p+'.self.query.weight',p+'.self.query.bias',p+'.self.key.weight',p+'.self.key.bias',
                    p+'.self.value.weight',p+'.self.value.bias',p+'.self.rpb',p+'.output.dense.weight',p+'.output.dense.bias']
def layer(p, double):
    r = [p+'.layernorm_before.weight',p+'.layernorm_before.bias'] + att(p+'.attention')
    if double: r += att(p+'.attention2')
    return r + [p+'.layernorm_after.weight',p+'.layernorm_after.bias',p+'.intermediate.dense.weight',p+'.intermediate.dense.bias',
                p+'.output.dense.weight',p+'.output.dense.bias']
names = emb()
for i in range(11): names += layer(f'encoder.layers.{i}.timelayer', True) + layer(f'encoder.layers.{i}.instlayer', False)
names += ['norm.weight','norm.bias']
for h in ('beat','downbeat','section','function'): names += [f'{h}_classifier.classifier.weight', f'{h}_classifier.classifier.bias']
files = sorted(glob.glob('/tmp/w/harmonix-fold*.pth'))
with open('ThirdParty/allin1/allinone16.bin', 'wb') as f:
    f.write(b'FKAIO2\0\0'); f.write(struct.pack('<ii', len(files), len(names)))
    for p in files:
        sd = torch.load(p, map_location='cpu', weights_only=True)['state_dict']
        assert set(sd.keys()) == set(names), set(sd.keys()) ^ set(names)
        for n in names: f.write(sd[n].numpy().astype('<f2').tobytes())
print(len(files), 'models', len(names), 'tensors', sum(sd[n].numel() for n in names), 'floats each')
