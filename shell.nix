{ pkgs ? import <nixpkgs> {} }:

pkgs.mkShell 
{
  packages = with pkgs; 
  [
    gcc
    gnumake
    pkg-config

    xorg.libX11
    xorg.libXinerama
    xorg.xorgproto
  ];

}
