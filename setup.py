from setuptools import setup, Extension
import pybind11

functions_module = Extension(
    name="yk_spatial",
    sources=["bindings.cpp"],
    include_dirs=[pybind11.get_include(), "."],
    extra_compile_args=["-std=c++20", "-O3", "-fvisibility=hidden"],
    language="c++",
)

setup(
    name="yk_spatial",
    version="0.2.1",
    author="Yashas K",
    author_email="yk-spatial-licensing@snpsu.edu.in",
    description="Zero-heap C++20 Spatio-Temporal Event Registry for Edge Robotics",
    ext_modules=[functions_module],
    python_requires=">=3.8",
)
