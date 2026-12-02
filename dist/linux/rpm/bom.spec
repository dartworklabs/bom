Name:		bom
Version:	1.0
Release:	1
Summary:	Practical and minimal image viewer

Group:		Productivity/Graphics/Viewers
License:	GPL-3.0-or-later
URL:		https://github.com/dartworklabs/bom
Source:	    https://github.com/dartworklabs/bom/archive/refs/tags/v%{version}.tar.gz

BuildRequires: pkgconfig
BuildRequires: pkgconfig(Qt5Concurrent) >= 5.9
BuildRequires: pkgconfig(Qt5Widgets) >= 5.9
BuildRequires: pkgconfig(Qt5Network) >= 5.9
BuildRequires: pkgconfig(Qt5X11Extras) >= 5.9


%description
Bom is a Qt image viewer designed with minimalism and usability in mind.

%prep
%autosetup -n bom-%{version}

%build
qmake-qt5
%make_build

%install
mkdir -p %{buildroot}/usr/bin/
cp bin/bom %{buildroot}/usr/bin/
mkdir -p %{buildroot}/usr/share/icons/GPLv3
cp -r dist/linux/hicolor %{buildroot}/usr/share/icons/
mkdir -p %{buildroot}/usr/share/applications
cp dist/linux/com.dartworklabs.Bom.desktop %{buildroot}/usr/share/applications/
mkdir -p %{buildroot}/usr/share/metainfo/
cp dist/linux/com.dartworklabs.Bom.appdata.xml %{buildroot}/usr/share/metainfo/

%files
/usr/bin/*
/usr/share/icons/*
/usr/share/applications/*
/usr/share/metainfo/*
%license LICENSE
%doc README.md

%changelog
