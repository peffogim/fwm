{ pkgs ? import <nixpkgs> {} }:

pkgs.mkShell 
{
  nativeBuildInputs = with pkgs; 
  [
    gcc
    gnumake
    pkg-config
  ];

  buildInputs = with pkgs; 
  [
    xorg.libX11
    xorg.libXinerama
    xorg.xorgproto
  ];
}
