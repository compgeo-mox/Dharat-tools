#!/usr/bin/env python3
"""Synthetic, end-to-end comparisons with the unmodified Dharat-tools.py.

Run with a Python environment containing numpy, pandas, scipy, openpyxl and
the GDAL Python bindings. No test data are downloaded or left in the repo.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import numpy as np
from openpyxl import load_workbook
from osgeo import gdal, ogr, osr

gdal.UseExceptions()


def fixture(directory, *, fill=False, flat=False, size=(9, 11), nodata=False,
            holes=False, edge=False, integer=False, negative=False, precision=False):
    inputs = directory / "input_data"
    inputs.mkdir(parents=True)
    rows, cols = size
    y, x = np.mgrid[:rows, :cols]
    bump = 0 if flat else (12 * np.exp(-((x - (cols - 1) / 2) ** 2 +
                                        (y - (rows - 1) / 2) ** 2) / 3.5))
    z = 100 + x * 0.3 + y * 0.2 + (-bump if fill else bump)
    if precision:
        z += 10000.00047  # XYZ Float32 conversion can affect subsequent round(3).
    if negative:
        z[3:5, 4:6] = -2.0
    if nodata:
        z[0, 0] = -9999
    if integer:
        z = np.rint(z).astype(np.int16)
    crs = osr.SpatialReference()
    crs.ImportFromEPSG(32632)
    crs.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
    dem = gdal.GetDriverByName("GTiff").Create(
        str(inputs / "dem.tif"), cols, rows, 1, gdal.GDT_Int16 if integer else gdal.GDT_Float64)
    dem.SetGeoTransform((500000, 10, 0, 5100000, 0, -10))
    dem.SetProjection(crs.ExportToWkt())
    dem.GetRasterBand(1).WriteArray(z)
    if nodata:
        dem.GetRasterBand(1).SetNoDataValue(-9999)
    dem = None
    boundary = ogr.GetDriverByName("ESRI Shapefile").CreateDataSource(str(inputs / "boundary.shp"))
    layer = boundary.CreateLayer("boundary", crs, ogr.wkbPolygon)

    def ring(left, top, right, bottom):
        result = ogr.Geometry(ogr.wkbLinearRing)
        for cx, cy in [(left, top), (right, top), (right, bottom),
                       (left, bottom), (left, top)]:
            result.AddPoint_2D(500000 + cx * 10, 5100000 - cy * 10)
        return result

    polygon = ogr.Geometry(ogr.wkbPolygon)
    margin = 1 if min(size) <= 4 else 2
    polygon.AddGeometry(ring(0 if edge else margin, 0 if edge else margin,
                            cols - margin, rows - margin))
    if holes:
        polygon.AddGeometry(ring(4, 3, 5, 4))
    feature = ogr.Feature(layer.GetLayerDefn())
    feature.SetGeometry(polygon)
    layer.CreateFeature(feature)
    if holes:
        polygon2 = ogr.Geometry(ogr.wkbPolygon)
        polygon2.AddGeometry(ring(cols - 1, rows - 1, cols, rows))
        feature2 = ogr.Feature(layer.GetLayerDefn())
        feature2.SetGeometry(polygon2)
        layer.CreateFeature(feature2)
        feature2 = None
    feature = None
    boundary = None


def run(command, directory, expected=0):
    process = subprocess.run(command, cwd=directory, text=True, capture_output=True,
                             timeout=120, env=os.environ.copy())
    if process.returncode != expected:
        raise AssertionError(f"{command} returned {process.returncode}, expected {expected}\n"
                             f"{process.stdout}\n{process.stderr}")
    return process


def excel(path):
    book = load_workbook(path, read_only=True, data_only=True)
    try:
        values = list(book.active.values)
        np.testing.assert_array_equal(values[0], np.arange(len(values[0])))
        return np.array(values[1:], dtype=float)
    finally:
        book.close()


def compare_outputs(cpp_dir, python_dir):
    cpp_snapshots = {path.name for path in (cpp_dir / "results").glob("interpolated[0-9]*.xlsx")}
    py_snapshots = {path.name for path in (python_dir / "results").glob("interpolated[0-9]*.xlsx")}
    assert cpp_snapshots == py_snapshots, "Stopping iteration / snapshot names differ"
    metric_pattern = r"Final Volume = ([\d.eE+-]+).*?Max Depth = ([\d.eE+-]+)"
    cpp_metrics = re.search(metric_pattern, (cpp_dir / "run.log").read_text())
    py_metrics = re.search(metric_pattern, (python_dir / "run.log").read_text())
    assert cpp_metrics and py_metrics, "Missing final volume/depth diagnostics"
    np.testing.assert_allclose([float(x) for x in cpp_metrics.groups()],
                               [float(x) for x in py_metrics.groups()], rtol=0, atol=1e-6)
    for name in ("original.xlsx", "interpolated_final.xlsx", "interpolated1.xlsx"):
        np.testing.assert_allclose(excel(cpp_dir / "results" / name),
                                   excel(python_dir / "results" / name), rtol=0, atol=2e-9)
    for folder, names in [("results/DEM", ["dem_resampled.tif", "final_interpolated.tif", "thickness.tif"]),
                          ("output_files", ["dem_resampled.tif", "DEM_clip.tif"])]:
        for name in names:
            cpp = gdal.Open(str(cpp_dir / folder / name))
            py = gdal.Open(str(python_dir / folder / name))
            np.testing.assert_allclose(cpp.GetGeoTransform(), py.GetGeoTransform(), rtol=0, atol=1e-8)
            cpp_values, py_values = cpp.ReadAsArray(), py.ReadAsArray()
            if folder == "results/DEM" and name == "thickness.tif" and np.isnan(py_values).all():
                # GDAL 3.8 can replace an all-zero raster with NaN when the
                # Python writer sets NoData AFTER WriteArray. The port sets
                # it before writing; verify the intended zero thickness.
                reference_thickness = (excel(python_dir / "results/original.xlsx") -
                                       excel(python_dir / "results/interpolated_final.xlsx"))
                np.testing.assert_array_equal(reference_thickness, 0)
                np.testing.assert_array_equal(cpp_values, 0)
            else:
                np.testing.assert_allclose(cpp_values, py_values, rtol=0, atol=2e-6, equal_nan=True)
            if not cpp.GetSpatialRef().IsSame(py.GetSpatialRef()):
                raise AssertionError("Output CRS differs")
            if folder == "results/DEM":
                assert cpp.GetRasterBand(1).DataType == gdal.GDT_Float32
                assert np.isnan(cpp.GetRasterBand(1).GetNoDataValue())
            cpp = py = None
    for name in ("box_xyz.xyz", "inn_xyz.xyz"):
        np.testing.assert_allclose(np.loadtxt(cpp_dir / "output_files" / name),
                                   np.loadtxt(python_dir / "output_files" / name),
                                   rtol=0, atol=1e-8, equal_nan=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, default=Path("build/Dharat-tools-cpp"))
    args = parser.parse_args()
    executable = str(args.executable.resolve())
    reference = Path(__file__).resolve().parents[1] / "Dharat-tools.py"
    base = ["--dem", "dem.tif", "--boundary", "boundary.shp", "--save-interval", "1"]
    cases = [
        ("excavation", {}, 10, []),
        ("fill", {"fill": True}, 10, ["--fill"]),
        ("resampling", {}, 5, ["--stop-delta-vol", "20"]),
        ("small_grid_fallback", {"size": (4, 4)}, 10, []),
        ("holes_multiple_polygons", {"holes": True}, 10, []),
        ("edge_no_extrapolation", {"edge": True}, 10, []),
        ("positive_elevation_filter", {"negative": True}, 10, []),
        ("xyz_elevation_precision", {"precision": True}, 10, ["--stop-delta-vol", "10"]),
    ]
    with tempfile.TemporaryDirectory(prefix="dharat-cpp-regression-") as temp:
        root = Path(temp)
        for name, fixture_options, resolution, extra in cases:
            cpp_dir, py_dir = root / name / "cpp", root / name / "python"
            fixture(cpp_dir, **fixture_options)
            fixture(py_dir, **fixture_options)
            command = base + ["--resolution", str(resolution)] + extra
            run([executable] + command, cpp_dir)
            run([sys.executable, str(reference)] + command, py_dir)
            compare_outputs(cpp_dir, py_dir)
            print(f"PASS: {name}")

        # Compare intended depth-only semantics directly with the Python
        # function: its CLI inadvertently retains default stop_delta_vol.
        for name, fill in [("max_depth", False), ("max_depth_fill", True)]:
            cpp_dir, py_dir = root / name / "cpp", root / name / "python"
            fixture(cpp_dir, fill=fill)
            fixture(py_dir, fill=fill)
            extra = ["--fill"] if fill else []
            run([executable] + base + ["--resolution", "10", "--stop-max-depth", "8"] + extra, cpp_dir)
            driver = ("import pathlib, runpy; "
                      f"m=runpy.run_path({str(reference)!r}); "
                      "[pathlib.Path(p).mkdir(parents=True,exist_ok=True) "
                      "for p in ['output_files','results/DEM']]; "
                      f"m['process_landslide_data']({fill!r},'dem.tif',10,'boundary.shp',1,None,8)")
            run([sys.executable, "-c", driver], py_dir)
            compare_outputs(cpp_dir, py_dir)
            print(f"PASS: {name}")

        # Extra input-validation and termination behavior of the port.
        safe = root / "safety"
        fixture(safe, flat=True)
        common = [executable] + base + ["--resolution", "10"]
        run(common + ["--stop-max-depth", "1000"], safe, expected=2)
        assert (safe / "results/DEM/final_interpolated.tif").is_file()
        assert "stagnated" in (safe / "run.log").read_text()
        for extra in [["--save-interval", "0"], ["--resolution", "nan"],
                      ["--stop-delta-vol", "-1"], ["--max-iterations", "-1"],
                      ["--stop-delta-vol", "1", "--stop-max-depth", "1"]]:
            run(common + extra, safe, expected=1)
        limited = root / "limited"
        fixture(limited)
        run(common + ["--stop-delta-vol", "0", "--max-iterations", "1"], limited, expected=2)
        assert (limited / "results/interpolated_final.xlsx").is_file()
        missing = root / "nodata"
        fixture(missing, nodata=True)
        run(common, missing, expected=1)
        int_dir = root / "integer"
        fixture(int_dir, integer=True)
        run(common, int_dir)
        assert np.isfinite(excel(int_dir / "results/interpolated_final.xlsx")).all()
        print("PASS: safety limits, validation, NoData rejection, integer DEM")
    print("All C++/Python comparisons passed.")


if __name__ == "__main__":
    main()
