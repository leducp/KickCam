import enum
from collections.abc import Sequence

import numpy as np
import numpy.typing as npt

__version__: str

class Curve(enum.Enum):
    linear = 0
    srgb = 1

class Patches:
    """The ColorChecker's 24 patches summed over the frames measured, row by row from dark skin."""

    def __init__(self) -> None: ...
    @property
    def sums(self) -> list[list[int]]:
        """RGB codes summed over each patch's box."""
    @property
    def pixels(self) -> list[int]: ...
    @property
    def clipped(self) -> list[bool]:
        """A code at or past 250 in any frame."""

class DeltaE:
    @property
    def mean(self) -> float:
        """CIE76 over the patches used."""
    @property
    def max(self) -> float: ...

class ColorFit:
    @property
    def gains(self) -> list[float]:
        """The gains given, corrected by the grey row, green unchanged."""
    @property
    def matrix(self) -> list[float]:
        """Row-major, on linear RGB, each row summing to one."""
    @property
    def used(self) -> list[bool]: ...
    @property
    def before(self) -> DeltaE:
        """Balanced, without the matrix."""
    @property
    def after(self) -> DeltaE: ...

def find_corners(
    image: npt.NDArray[np.uint8],
) -> list[list[float]]:
    """The four (x, y) centres of dark skin, bluish green, black and white in an RGB8 image of shape (height, width, 3).

    Raises ValueError when no 6 x 4 lattice of uniform squares shows.
    """

def measure(
    image: npt.NDArray[np.uint8],
    corners: Sequence[Sequence[float]],
    patches: Patches,
) -> None:
    """Adds an RGB8 image of shape (height, width, 3) to patches.

    Corners are the four (x, y) centres of dark skin, bluish green, black and white. Raises ValueError for a patch off
    the image.
    """

def fit(patches: Patches, gains: Sequence[float] = (1.0, 1.0, 1.0), curve: Curve = Curve.srgb) -> ColorFit:
    """Fits gains and a colour matrix from patches developed with these gains, this curve and no matrix.

    Raises ValueError with fewer than two greys or twelve patches usable, or for a gain or coefficient past the
    processing bounds.
    """
