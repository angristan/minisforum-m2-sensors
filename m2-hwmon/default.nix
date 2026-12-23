{
  stdenv,
  kernel,
  kernelModuleMakeFlags,
}:
stdenv.mkDerivation {
  name = "minisforum-m2-hwmon-${kernel.version}";
  src = ./.;
  nativeBuildInputs = kernel.moduleBuildDependencies;
  makeFlags = kernelModuleMakeFlags ++ [
    "-C"
    "${kernel.dev}/lib/modules/${kernel.modDirVersion}/build"
    "M=$(PWD)"
    "INSTALL_MOD_PATH=${placeholder "out"}"
    "DEPMOD=true"
  ];
  buildTargets = [ "modules" ];
  installTargets = [ "modules_install" ];
}
