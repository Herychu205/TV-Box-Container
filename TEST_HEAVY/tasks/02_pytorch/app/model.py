import torch

def make():
    return torch.nn.Sequential(torch.nn.Linear(32, 128), torch.nn.ReLU(),
                               torch.nn.Linear(128, 64), torch.nn.ReLU(), torch.nn.Linear(64, 4))
